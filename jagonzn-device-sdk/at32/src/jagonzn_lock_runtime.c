/*
 * 实现概述：锁具业务运行时核心协调器，统一编排下行命令分派、持久日志防重放、锁控 UART 观测、
 *           持久化上行来源队列（三银行与隔离证据通道）、平台业务入库回执确认与周期运行诊断。
 * 命令分派架构（15 条设备命令面）：
 *   - 第 1 条 readDoorState 由上层 tl_command_dispatch 直接采样消抖门磁回复；
 *   - 其余 14 条由本文件 tl_lock_runtime_command 承接：readFirmwareVersion + 13 条锁控 UART 命令。
 * 主要条件编译开关：
 *   - TL_NATIVE_PC_ONLY_LAYOUT3 / TL_NATIVE_PC_ONLY_LAYOUT4：切换 8 页布局（owned_pages=TLP8）；
 *   - TL_TEST_OPEN_OVERRIDE：仅实验构建放行一次新 ID 覆盖单条未决 OPEN；
 *   - TL_DOOR_CONFIRMATION：JT808 式门磁跃迁确认模式（开锁须门关、关锁须门开，以落盘门磁跃迁为完成证据）；
 *   - TL_STORAGE_DIAGNOSTICS（含 TL_STACK_WATERMARK / TL_COMMAND_FORENSICS / TL_UART_DIAGNOSTICS / TL_TX_DIAGNOSTICS）：
 *     周期性在空闲在线窗口上报三银行计数/代际、主栈写入下界、命令取证与串口诊断日志。
 */
#include "jagonzn_lock_runtime.h"
#include "jagonzn_client.h"
#include "jagonzn_lock_seal.h"
#include "jagonzn_lock_uart.h"
#include "jagonzn_quarantine.h"
#include <string.h>
#include <stdio.h>
#include "jagonzn_format.h"

/* 防编译器优化消除的易失清零函数，用于在命令处理退出前擦除密码/卡号明文及密文栈缓冲。 */
static void wipe(void *data, size_t size)
{ volatile unsigned char *p = data; while (size--) *p++ = 0; }

/*
 * 传给 tl_lock_control_begin_checked 的发帧前终次新鲜度时钟回调：
 *   - 若当前为密文用户命令（sealed_request_id 非空），在慢速 Flash 擦写登记之后、发 UART 之前，
 *     额外复核客户端 requestId 是否仍在启动后且不超过 15 秒窗口内，超时则返回 0 触发 COMMAND_EXPIRED 中止发送。
 */
static uint64_t clock_now(void *context, uint32_t *ticks)
{
    tl_lock_runtime *r = context;
    uint64_t time = r->clock(r->context, ticks), issued;
    if (r->sealed_request_id[0] && (tl_lock_command_time(r->sealed_request_id, &issued) ||
        issued > time+r->features.clock_uncertainty_ms || (issued <= time && time-issued > 15000))) return 0;
    return time;
}

/* 串口发送适配回调，将已编码锁控帧透传给板级 UART 写接口。 */
static int emit(void *context, const unsigned char *bytes, size_t size)
{
    tl_lock_runtime *r = context; return r->emit(r->context, bytes, size);
}

/*
 * 发帧前持久登记回调：
 *   - 密文用户指令先将客户端 requestId 写入命令日志防重放，再登记平台 commandId 与完整计划；
 *   - 任一登记失败即返回 TL_CTL_PERSIST_FAILED，彻底阻止无日志落盘的串口动作。
 */
static int reserve(void *context, const char *id, const tl_lock_plan *plan)
{
    tl_lock_runtime *r = context;
    if (r->sealed_request_id[0] && tl_lock_journal_reserve(&r->journal, r->sealed_request_id, plan)) return TL_CTL_PERSIST_FAILED;
    return tl_lock_journal_reserve(&r->journal, id, plan);
}

/*
 * 运行时初始化：
 *   1) 严格核验特征配置块魔数(TLF1)、版本(1)、独占存储页签章(TLP8 或 TLP4)、时区偏移(-720..840)与时钟容差(<=1000ms)；
 *   2) 默认开启 JG-M01 已确认的全部 13 条命令及旧远程空闲关联/防拆通知资格；
 *   3) 校验系统时钟处于 2024～2099，打开命令日志与主队列，绑定模型版本与域隔离 HMAC 设备身份指纹；
 *   4) 清除跨启动门态缓存（避免用旧启动门态误判本次门态跃迁）；
 *   5) 扫描持久化命令日志中的 PENDING/UNKNOWN 记录，恢复串口回包污染位（仅真正未决串口置位，跳过 RECEIPT_ONLY）
 *      并标记 unresolved_open，阻止上次未决开锁未人工对账前重复发新开锁；
 *   6) 若启用 TL_STORAGE_DIAGNOSTICS，生成本次启动 UUIDv4 并设定 10s 后首次上报诊断日志。
 */
int tl_lock_runtime_init(tl_lock_runtime *r, const tl_runtime_features *features,
    const tl_journal_storage *storage, const tl_journal_storage *outbox, tl_lock_clock clock, tl_lock_emit write, void *context)
{
    uint32_t ticks;
    unsigned i;
    uint64_t time;
    unsigned char identity[32];
    /* 核验配置块就绪魔数、结构版本、对应 Flash 布局页签章及时间参数边界。 */
    if (!r || !features || features->ready != TL_RUNTIME_FEATURE_READY || features->version != 1 ||
        #if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
        features->owned_pages != 0x544C5038u ||
#else
        features->owned_pages != 0x544C5034u ||
#endif
        !memchr(features->model_version, 0, 33) ||
        features->lock_utc_offset_minutes < -720 || features->lock_utc_offset_minutes > 840 || features->clock_uncertainty_ms > 1000 ||
        !clock || !write) return -1;
    memset(r, 0, sizeof(*r)); r->features = *features; r->clock = clock; r->emit = write; r->context = context;
    /* JG-M01 已确认的通知及旧锁控回执兼容默认启用，不依赖临时 PC 功能许可。 */
    r->features.protocol.verified_operations = ((1u << TL_CTL_OPERATION_COUNT) - 1u) |
        TL_CTL_LEGACY_REMOTE_IDLE | TL_CTL_TAMPER_NOTICE;
    time = clock(context, &ticks);
    if (time < 1704067200000ULL || time > 4102444799999ULL ||
        tl_lock_journal_open(&r->journal, storage) || tl_lock_outbox_open(&r->outbox, outbox)) return -1;
    if (tl_lock_outbox_model(&r->outbox, features->model_version)) return -1;
    if (tl_client_journal_digest(NULL,(const unsigned char *)"source-identity/v1",18,identity) ||
        tl_lock_outbox_identity(&r->outbox,identity)) return -1;
    /* 持久来源保留原观测；跨启动的门态缓存不能作为本次发生事件的基线。 */
    r->outbox.door_known = 0;
    tl_lock_control_init(&r->control, time+features->clock_uncertainty_ms);
    r->control.clock_uncertainty_ms=features->clock_uncertainty_ms;
    /* 恢复重启前遗留的未决命令污染位与未决开锁安全锁。 */
    for (i=0;i<r->journal.count;++i) if
        (r->journal.entries[i].state==TL_CTL_PENDING || r->journal.entries[i].state==TL_CTL_UNKNOWN) {
        if (r->journal.entries[i].state==TL_CTL_PENDING ||
            r->journal.entries[i].result!=TL_CTL_RECEIPT_ONLY)
            tl_lock_control_uncertain(&r->control, r->journal.entries[i].operation);
        if (r->journal.entries[i].operation==TL_CTL_OPEN) {
            r->unresolved_open=1;
#ifdef TL_TEST_OPEN_OVERRIDE
            ++r->journal_open_count;
#endif
        }
    }
#ifdef TL_STORAGE_DIAGNOSTICS
    if(tl_client_boot_id(r->diagnostic_boot)) return -1;
    r->diagnostic_due=ticks+10000;
#endif
    r->quarantine_due=ticks+3000;r->initialized = 1; return 0;
}

/* 按命令操作码格式化事实终态 SUCCESS 的 JSON 响应负载（readRelockDelay 含 seconds，openLock 含 unlockCount，其余为空对象）。 */
static void command_output(char *output,size_t capacity,unsigned operation,uint32_t value)
{
    snprintf(output,capacity,operation==TL_CTL_READ_DELAY ? "{\"seconds\":%lu}" :
        operation==TL_CTL_OPEN ? "{\"unlockCount\":%lu}" : "{}",(unsigned long)value);
}

/*
 * 下行命令分派与执行入口（承接除 readDoorState 外的 14 条命令，共构成 15 条设备命令面）：
 *   支持命令表：
 *     0) readFirmwareVersion（只读，要求 <=3s 新鲜心跳，直接返回网络固件与锁控版本号）
 *     1..13) openLock / closeLock / readRelockDelay / setRelockDelay / cancelLockAlarm / setBuzzer /
 *            playVoice / registerPasswordUser / registerCardUser / removePasswordUser / removeCardUser /
 *            setLockTime / restoreFactory
 *   主要错误码说明（返回 -1 时写入 *error）：
 *     - INVALID_INPUT           : 参数缺失/多余键/数值越界/计划非法
 *     - UNSUPPORTED_COMMAND     : 未知命令名
 *     - STATE_UNAVAILABLE       : 心跳超时(>3s)、门态未知、门态前置不符(TL_DOOR_CONFIRMATION)或开锁计数倒退
 *     - INVALID_SEALED_INPUT    : 密码/卡片命令密文解封、requestId 格式或 AAD 校验失败
 *     - TIME_UNAVAILABLE        : setLockTime 的 commandId 签发时间无效或超出 2024～2099
 *     - COMMAND_CONFLICT        : 同 commandId 携带不同参数计划
 *     - COMMAND_EXPIRED         : 命令早于启动/早于日志时间下界/超过 15s 新鲜窗口，或已标记 NOT_SENT/RECONCILED
 *     - PERSISTENCE_UNAVAILABLE : Flash 命令日志读写失败
 *     - EXECUTION_RESULT_UNKNOWN: 已写串口但无法建立物理因果确认（含历史 UNKNOWN 重查）
 *     - PREVIOUS_OPEN_UNRESOLVED: 存在历史未决开锁记录，须人工对账后方允许再次开锁
 *     - SEALED_REQUEST_EXPIRED / SEALED_REQUEST_REPLAY: 密文 requestId 过期或重放
 *     - COMMAND_CAPACITY / RECORD_CAPACITY / CONTROLLER_BUSY: 日志槽满 / 上行队列余量不足 / 串口正忙
 */
int tl_lock_runtime_command(void *context, const char *id, const char *key,
    const tl_command_input *input, char *output, size_t capacity, const char **error)
{
    /* 与 TL_CTL_OPEN .. TL_CTL_FACTORY 枚举下标严格对应的 13 条锁控操作名表。 */
    static const char *const names[] = {"openLock","closeLock","readRelockDelay","setRelockDelay",
        "cancelLockAlarm","setBuzzer","playVoice","registerPasswordUser","registerCardUser",
        "removePasswordUser","removeCardUser","setLockTime","restoreFactory"};
    tl_lock_runtime *r = context;
    tl_lock_request request;
    tl_lock_plan plan;
    unsigned char sealed[50];
    unsigned operation, state;
    uint32_t ticks, value;
    uint64_t time;
    uint64_t request_time = 0;
    char request_id[37] = {0};
    int result = -1, found;
    const char *keys = "";
    if (!r || !r->initialized || !id || !key || !input || !error) return -1;
    *error = "INVALID_INPUT"; memset(&request, 0, sizeof(request)); memset(&plan, 0, sizeof(plan));
    time = clock_now(r, &ticks);
    /* 只读固件版本查询：不写日志、不发串口，直接读取 3 秒内有效心跳中的锁控版本号。 */
    if (!strcmp(key, "readFirmwareVersion")) {
        if (tl_command_input_keys(input, "")) goto done;
        if (!r->heartbeat_known || (uint32_t)(ticks-r->heartbeat_tick) > 3000) { *error = "STATE_UNAVAILABLE"; goto done; }
        result = snprintf(output, capacity, "{\"networkVersion\":\"2.2.0-dev\",\"controllerVersion\":%u}", r->heartbeat.version);
        result = result > 0 && (size_t)result < capacity ? 1 : -1; goto done;
    }
    for (operation = 0; operation < TL_CTL_OPERATION_COUNT; ++operation) if (!strcmp(key, names[operation])) break;
    if (operation == TL_CTL_OPERATION_COUNT) { *error = "UNSUPPORTED_COMMAND"; goto done; }
    request.operation = operation;
    /* 严格按操作类型白名单校验入参键集合，拒绝多余未知字段。 */
    if (operation == TL_CTL_SET_DELAY) keys = "seconds";
    else if (operation == TL_CTL_BUZZER) keys = "operation";
    else if (operation == TL_CTL_VOICE) keys = "voiceId";
    else if (operation == TL_CTL_REMOVE_PASSWORD || operation == TL_CTL_REMOVE_CARD) keys = "userId";
    else if (operation == TL_CTL_PASSWORD || operation == TL_CTL_CARD) keys = "requestId,sealed";
    if (tl_command_input_keys(input, keys)) goto done;
    if (*keys && operation != TL_CTL_PASSWORD && operation != TL_CTL_CARD) {
        if (tl_command_field_uint(input, keys, &value)) goto done;
        if (operation == TL_CTL_REMOVE_PASSWORD || operation == TL_CTL_REMOVE_CARD) request.user_id = value;
        else request.argument = value;
    } else if (operation == TL_CTL_PASSWORD || operation == TL_CTL_CARD) {
        /* 密码/卡片下发采用 AES-GCM 密文封包（50B），AAD 绑定 requestId 与命令名且禁止与 commandId 复用。 */
        if (tl_command_field_text(input, "requestId", request_id, sizeof(request_id)) ||
            tl_lock_command_time(request_id, &request_time) || !strcmp(request_id, id) ||
            tl_command_field_hex(input, "sealed", sealed, sizeof(sealed)) ||
            tl_lock_seal_open(tl_client_journal_digest, NULL, request_id, key, sealed, &request)) { *error = "INVALID_SEALED_INPUT"; goto done; }
    } else if (operation == TL_CTL_TIME) {
        uint64_t issued;
        if (tl_lock_command_time(id, &issued) || issued < 1704067200000ULL || issued > 4102444799999ULL) {
            *error = "TIME_UNAVAILABLE"; goto done;
        }
        /* 同一 commandId 跨启动保持原授时时间，不用新的发送时间改变持久计划。 */
        /* 已校验 UTC 加时区仍在 32 位范围；锁控年基点为 2000（calendar[0] 为 1970 偏移故减 30）。 */
        tl_lock_calendar((uint32_t)((int64_t)(issued/1000)+(int64_t)r->features.lock_utc_offset_minutes*60), request.calendar);
        request.calendar[0]-=30;
    }
    result = tl_lock_control_plan(&r->features.protocol, &request, &plan);
    if (result < 0) { *error = "INVALID_INPUT"; goto done; }
    /* 先在持久化日志中恢复旧 commandId，跨重启绝不重发；PENDING 只回 ACK，不猜测物理结果。 */
    found = operation == TL_CTL_READ_DELAY ? 0 : tl_lock_journal_find(&r->journal, id, &plan, &state, &value);
    if (found < 0) { *error = found == TL_CTL_CONFLICT ? "COMMAND_CONFLICT" : found==TL_CTL_EXPIRED ? "COMMAND_EXPIRED" : "PERSISTENCE_UNAVAILABLE"; result = -1; goto done; }
    if (found == 1) {
        if (state == TL_CTL_NOT_SENT || state == TL_CTL_RECONCILED) { *error="COMMAND_EXPIRED"; result=-1; goto done; }
        if (state == TL_CTL_REPORTED) {
            command_output(output,capacity,operation,value); result = 1;
        } else if(state==TL_CTL_UNKNOWN) { *error="EXECUTION_RESULT_UNKNOWN"; result=-1; }
        else result = 0;
        goto done;
    }
    /* 未决开锁拦截：防止上次开锁结果不明时盲目重开造成物理安全风险。 */
    if (operation==TL_CTL_OPEN && r->unresolved_open) {
#ifndef TL_TEST_OPEN_OVERRIDE
        *error="PREVIOUS_OPEN_UNRESOLVED"; result=-1; goto done;
#else
        /* 仅实验构建允许一次新 ID 开锁；旧 ID 仍在前面的耐久查找处拒绝重放。
         * 新动作写入同一日志后，重启时日志中会有多条 OPEN，覆盖入口自动关闭。 */
        if (r->test_open_override_used || r->journal_open_count!=1) {
            *error="PREVIOUS_OPEN_UNRESOLVED"; result=-1; goto done;
        }
#endif
    }
    /* 日志接近满槽（预留 2 槽给密文双登记）时先尝试回收 20 秒前可安全退出的历史条目。 */
    if (operation!=TL_CTL_READ_DELAY && r->journal.count>TL_JOURNAL_LIMIT-2 && tl_lock_journal_collect(&r->journal,time)) {
        *error="PERSISTENCE_UNAVAILABLE"; result=-1; goto done;
    }
    /* 密文指令额外校验客户端 requestId 的新鲜度、未重放以及至少 2 个空闲日志槽。 */
    if (request_id[0]) {
        if (request_time <= r->control.boot_ms || request_time > time+r->features.clock_uncertainty_ms ||
            (request_time <= time && time-request_time > 15000)) {
            *error = "SEALED_REQUEST_EXPIRED"; result = -1; goto done;
        }
        if (tl_lock_journal_find(&r->journal, request_id, &plan, &state, &value) != 0) {
            *error = "SEALED_REQUEST_REPLAY"; result = -1; goto done;
        }
        if (r->journal.count > TL_JOURNAL_LIMIT-2) { *error = "COMMAND_CAPACITY"; result = -1; goto done; }
        strcpy(r->sealed_request_id, request_id);
    }
#ifdef TL_DOOR_CONFIRMATION
    /* JT808 式基线前置：开锁须当前门关，关锁须当前门开；缺门态或目标态已满足时不发送串口指令。 */
    if ((operation == TL_CTL_OPEN || operation == TL_CTL_CLOSE) &&
        (!r->door_known || (operation == TL_CTL_OPEN ? r->door_open : !r->door_open))) {
        *error = "STATE_UNAVAILABLE"; result = -1; goto done;
    }
#endif
    /* 远程开锁严格前置：须有 3 秒内新鲜心跳与已知门态、主队列留有开锁事件落盘余量、且心跳计数未倒退。 */
    if (operation == TL_CTL_OPEN && (!r->heartbeat_known || !r->door_known ||
        (uint32_t)(ticks-r->heartbeat_tick) > 3000)) { *error = "STATE_UNAVAILABLE"; result = -1; goto done; }
    if (operation == TL_CTL_OPEN && (!r->outbox.ready || r->outbox.count >= TL_OUTBOX_LIMIT-
        ((r->features.protocol.verified_operations&TL_CTL_LEGACY_REMOTE_IDLE)!=0))) {
        *error = "RECORD_CAPACITY"; result = -1; goto done;
    }
    if (operation==TL_CTL_OPEN && r->outbox.count_known &&
        (int32_t)(r->heartbeat.unlock_count-r->outbox.unlock_count)<0) {
        *error="STATE_UNAVAILABLE"; result=-1; goto done;
    }
    /* 串口 RAM 槽与 Flash 耐久去重分离：未知动作的原 ID 仍由 Flash 保护；
     * 未落盘的只读查询仅在原 ID 已过 15 秒执行时限后回收，避免提前回收触发重发。 */
    if (!r->control.active && r->control.count==TL_CTL_CACHE_SIZE) {
        unsigned i;
        uint64_t cached_issued;
        for (i=0;i<r->control.count;++i) if (r->control.entries[i].state==TL_CTL_REPORTED ||
            r->control.entries[i].state==TL_CTL_RECEIVED ||
            (r->control.entries[i].state==TL_CTL_UNKNOWN &&
             (r->control.entries[i].plan.operation!=TL_CTL_READ_DELAY ||
              (!tl_lock_command_time(r->control.entries[i].command_id,&cached_issued) &&
               time>cached_issued && time-cached_issued>15000)))) {
            --r->control.count;
            memmove(r->control.entries+i,r->control.entries+i+1,(r->control.count-i)*sizeof(r->control.entries[0]));
            break;
        }
    }
    /* 执行“先持久登记 -> 终次新鲜度复核 -> 占槽发送 UART”原子受控启动。 */
    result = tl_lock_control_begin_checked(&r->control, id, &plan, time, ticks,
        r->heartbeat.unlock_count, reserve, emit, clock_now, r);
#ifdef TL_TEST_OPEN_OVERRIDE
    if(result>=0 && operation==TL_CTL_OPEN && r->unresolved_open) {
        r->test_open_override_used=1;
        ++r->journal_open_count;
    }
#endif
#ifdef TL_DOOR_CONFIRMATION
    /* 锁定本次下发瞬间的门态基线，后续 poll 仅采信相对该基线的单次方向匹配跃迁。 */
    if (operation == TL_CTL_OPEN || operation == TL_CTL_CLOSE) {
        r->door_baseline_known = result >= 0;
        r->door_baseline_open = result >= 0 ? r->door_open : 0;
    }
#endif
    if (result < 0) {
        /* 若已写入 PENDING 日志但在发 UART 前的终次时钟复核超时，补记 NOT_SENT 表明未触碰串口。 */
        if (result==TL_CTL_EXPIRED && operation!=TL_CTL_READ_DELAY &&
            tl_lock_journal_find(&r->journal,id,&plan,&state,&value)==1 && state==TL_CTL_PENDING &&
            tl_lock_journal_result(&r->journal,id,TL_CTL_NOT_SENT,0)) ++r->errors;
        *error = result == TL_CTL_EXPIRED ? "COMMAND_EXPIRED" : result == TL_CTL_BUSY ? "CONTROLLER_BUSY" :
            result == TL_LOCK_FULL ? "COMMAND_CAPACITY" : result == TL_CTL_CONFLICT ? "COMMAND_CONFLICT" : "PERSISTENCE_UNAVAILABLE";
    } else {
        tl_lock_execution *entry = &r->control.entries[result-1];
        if (entry->state == TL_CTL_REPORTED) {
            command_output(output,capacity,entry->plan.operation,entry->observation.result_value); result = 1;
        } else result = 0;
        /* 若 emit 写串口返回错误，底层已置 UNKNOWN；同步持久化 UNKNOWN 并上报结果未知错误码。 */
        if (entry->state == TL_CTL_UNKNOWN && entry->plan.operation != TL_CTL_READ_DELAY &&
            tl_lock_journal_result(&r->journal, id, TL_CTL_UNKNOWN, 0)) ++r->errors;
        if(entry->state==TL_CTL_UNKNOWN) { *error="EXECUTION_RESULT_UNKNOWN"; result=-1; }
    }
done:
    /* 无论成功或失败，统一清除暂存 requestId 并安全擦除栈上的明文/密文/计划敏感内存。 */
    r->sealed_request_id[0] = 0;
    wipe(&request, sizeof(request)); wipe(&plan, sizeof(plan)); wipe(sealed, sizeof(sealed)); return result;
}
/* 命令获得事实终态后：先将 REPORTED 终态落盘（只读查询除外），落盘成功后再向平台上报 SUCCESS 回复。 */
static void finish_command(tl_lock_runtime *r,tl_lock_execution *entry,uint32_t ticks)
{
    char output[48];
    int result=entry->plan.operation==TL_CTL_READ_DELAY ? 0 :
        tl_lock_journal_result(&r->journal,entry->command_id,TL_CTL_REPORTED,entry->observation.result_value);
    if(!result) {
        command_output(output,sizeof(output),entry->plan.operation,entry->observation.result_value);
        if(tl_client_complete_command(entry->command_id,output,ticks)<0) ++r->errors;
    } else ++r->errors;
}

/*
 * 观测锁控板回包帧并驱动当前在途命令状态迁移：
 *   - 特殊时序保护：若 OPEN 命令在收到首个正 ACK(0xA2=0) 前，心跳开锁计数已相对基线发生变化，
 *     则标记 controller_ack=2 使其无法建立旧协议空闲计数关联；
 *   - observation==3（setRelockDelay 收到 ACK/确认后）：发送固定只读 09 查询帧核验实际生效延时，发帧失败转 UNKNOWN；
 *   - observation==2（仅收到协议接收回执，无物理结果证据）：日志记 UNKNOWN+TL_CTL_RECEIPT_ONLY 并上报结果未知；
 *   - PENDING 转 UNKNOWN：若为 OPEN 则锁止 unresolved_open，落盘 UNKNOWN 并上报结果未知；
 *   - observation==1（已获物理事实终态）：调用 finish_command 落盘并回复 SUCCESS。
 */
static void observe_command(tl_lock_runtime *r,const tl_uart_frame *frame,uint32_t ticks)
{
    unsigned active=r->control.active;
    unsigned before=active ? r->control.entries[active-1].controller_ack : 0;
    unsigned was_pending=active && r->control.entries[active-1].state==TL_CTL_PENDING;
    int observation=tl_lock_control_observe(&r->control,frame,ticks);
    if(active && !before && frame->command==0xA2 && frame->size==1 && !frame->payload[0] &&
       r->control.entries[active-1].plan.operation==TL_CTL_OPEN &&
       (!r->heartbeat_known || r->heartbeat.unlock_count!=r->control.entries[active-1].baseline_count))
        r->control.entries[active-1].controller_ack=2; /* 计数先变再到的 ACK 不能建立因果关联。 */
    if(observation==3 && active) {
        /* 固定只读 09 帧（payload=00/01/00），不占用临时编码缓冲；末尾累加校验和为 0x0E。 */
        static const unsigned char query[]={0x55,0xaa,2,9,3,0,0,1,0,0x0e};
        tl_lock_execution *entry=&r->control.entries[active-1];
        if(emit(r,query,sizeof(query))) {
            entry->state=TL_CTL_UNKNOWN;
            if(tl_lock_journal_result(&r->journal,entry->command_id,TL_CTL_UNKNOWN,0)) ++r->errors;
            if(tl_client_unknown_command(entry->command_id,ticks)<0) ++r->errors;
        }
        return;
    }
    if (observation==2 && active) {
        tl_lock_execution *entry=&r->control.entries[active-1];
        if (tl_lock_journal_result(&r->journal,entry->command_id,TL_CTL_UNKNOWN,TL_CTL_RECEIPT_ONLY)) ++r->errors;
        if(tl_client_unknown_command(entry->command_id,ticks)<0) ++r->errors;
        return; /* 接收事实不等于物理完成，明确报告未知。 */
    }
    if (active && was_pending && r->control.entries[active-1].state==TL_CTL_UNKNOWN) {
        tl_lock_execution *entry=&r->control.entries[active-1];
        if(entry->plan.operation==TL_CTL_OPEN) r->unresolved_open=1;
        if(entry->plan.operation!=TL_CTL_READ_DELAY &&
           tl_lock_journal_result(&r->journal,entry->command_id,TL_CTL_UNKNOWN,0)) ++r->errors;
        if(tl_client_unknown_command(entry->command_id,ticks)<0) ++r->errors;
    }
    if (observation == 1 && active) {
        finish_command(r,&r->control.entries[active-1],ticks);
    }
}

/*
 * 锁控 UART 完整帧入口：
 *   1) 非心跳帧（command!=1，如 0xA2/0x09/0x0A）直接送 observe_command；
 *   2) 心跳帧（command==1）解析 22B 负载，检测 unlock_count/ble 变更或锁控时钟从未校时恢复到 2024～2099，
 *      刷新 heartbeat 快照并更新 status_dirty；
 *   3) 非 TL_DOOR_CONFIRMATION 模式下，若满足旧锁控远程开锁无 Path 兼容条件（ACK 无污染、连续两帧单步计数 +1、
 *      基线一致），将本地副本标记为 Path1/occurred=1 关联来源（绝不改写原 UART 帧或 r->heartbeat）；
 *   4) Path8 防拆发生（occurred==1）：按合成防拆格式（sensor=4）可靠入队，允许原始 UTC 为 0 交隔离区处理；
 *   5) 空闲心跳（!occurred）：调用 idle_count 维护去重基线；若 status_dirty 且门态/时间可信则入队普通快照；再观测命令；
 *   6) 事件心跳（Path 1..4 开锁 / Path 6 试错 / Path 7 异常开门）：先在内存快速去重，再编码为 16B 记录可靠持久化；
 *      坚持“先落盘来源原件，再回复远程开锁命令 SUCCESS”，避免先答成功却丢失开锁记录。
 */
int tl_lock_runtime_frame(tl_lock_runtime *r, const tl_uart_frame *frame, uint32_t ticks, unsigned known, unsigned door)
{
    tl_uart_heartbeat heartbeat;
    unsigned char raw[16];
    unsigned valid,status_changed,correlated=0,sensor=known ? 0 : 2;
    int result;
    if (!r || !r->initialized || !frame || known > 1 || door > 1) return -1;
    r->door_known = known; r->door_open = door;
    if (frame->command != 1) { observe_command(r,frame,ticks); return 0; }
    if (tl_lock_uart_heartbeat(frame, &heartbeat) != 1) { ++r->errors; return -1; }
    /* 无效原始时间仍隔离保存；时间恢复本身也需要一份新的可信属性快照。 */
    status_changed = r->status_dirty || !r->heartbeat_known || r->heartbeat.unlock_count != heartbeat.unlock_count || r->heartbeat.ble != heartbeat.ble ||
        ((uint32_t)(r->heartbeat.utc-1704067200u)>2398377599u && (uint32_t)(heartbeat.utc-1704067200u)<=2398377599u);
    r->status_dirty=status_changed;
    r->heartbeat = heartbeat; r->heartbeat_tick = ticks; r->heartbeat_known = 1;
#ifndef TL_DOOR_CONFIRMATION
    /* 旧锁控远程开锁关联兼容路径（TL_DOOR_CONFIRMATION 启用时关闭，改由门磁跃迁确认）。 */
    if((r->features.protocol.verified_operations&TL_CTL_LEGACY_REMOTE_IDLE) &&
       !(r->control.reply_taint&TL_CTL_TAINT_ACK) &&
       tl_lock_control_legacy_remote(&r->control,&heartbeat,ticks) && known && r->outbox.ready &&
       r->outbox.count_known && r->outbox.unlock_count==r->control.entries[r->control.active-1].baseline_count) {
        /* 旧协议命令关联的业务记录，绝不改写原 UART 帧或 r->heartbeat 缓存中的 Path0/Sta0。 */
        heartbeat.path=1; heartbeat.occurred=1; correlated=1;
    }
#endif
    /* Path8 本板防拆通知：仅处理 occurred==1 发生态，不生成恢复态语义。 */
    if (heartbeat.path==8) {
        if (!(r->features.protocol.verified_operations&TL_CTL_TAMPER_NOTICE) || heartbeat.occurred!=1) return 0;
        /* 专用标记（sensor=4）区分合成防拆来源，不借用开锁类型或门态；原始 UTC 可为 0。 */
        if (tl_lock_uart_tamper(&heartbeat,raw)!=1) return -1;
        valid=0; sensor=4; goto persist_record;
    }
    /* 空闲心跳：推进空闲计数基线、按需补发状态快照，并将帧送交命令观测器（如授时确认）。 */
    if (!heartbeat.occurred) {
        if (tl_lock_outbox_idle_count(&r->outbox,heartbeat.unlock_count,heartbeat.utc)) ++r->errors;
        if (status_changed && known && heartbeat.utc>=1704067200u && heartbeat.utc<=4102444799u && tl_lock_uart_snapshot(heartbeat.utc,
            heartbeat.unlock_count, heartbeat.ble, door, raw) == 1) {
            result = tl_lock_outbox_push_reliable(&r->outbox, raw, 0, 0, tl_client_next_id, NULL);
            if (result < 0) { ++r->errors; if (result==TL_LOCK_FULL) ++r->queue_full; }
            else r->status_dirty=0;
        }
        observe_command(r,frame,ticks);
        return 0;
    }
    /* 业务事件心跳快速去重与乱序拦截（Path 1..4 开锁；Path 6 试错告警；Path 7 异常开门）。 */
    if (heartbeat.path >= 1 && heartbeat.path <= 4) {
        if (r->outbox.count_known && heartbeat.unlock_count == r->outbox.unlock_count) { ++r->records_repeated; return 0; }
        if (r->outbox.count_known && (int32_t)(heartbeat.unlock_count-r->outbox.unlock_count) <= 0) { ++r->errors; return -1; }
    } else if (heartbeat.path == 6 || heartbeat.path == 7) {
        if (r->outbox.notice_active == (heartbeat.path == 6 ? 13u : 15u)) { ++r->records_repeated; return 0; }
    } else return 0;
    /* 即使时钟或门态未知也使用 pending 编码保留原件（sensor=2 标记未知门态），由隔离通道上送证据。 */
    result = tl_lock_uart_record_pending(&heartbeat, known, door, raw, &valid);
    if (result != 1) { if (result < 0) ++r->errors; return result; }
persist_record:
    result = tl_lock_outbox_push_reliable(&r->outbox, raw, valid, sensor, tl_client_next_id, NULL);
    if (result < 0) { ++r->errors; if (result==TL_LOCK_FULL) ++r->queue_full; return result; }
    if (result > 0) ++r->records_seen;
    else ++r->records_repeated;
    if(sensor==4) return result;
    /* 开锁来源先耐久提交，再更新命令终态和回复。写页失败或门态未知时不能
     * 先给 SUCCESS 再丢掉对应开锁事件；迟到/重复来源仍由各自的因果检查处理。 */
    if(correlated && result>0) {
        tl_lock_execution *entry=&r->control.entries[r->control.active-1];
        entry->observation.result_value=heartbeat.unlock_count; entry->state=TL_CTL_REPORTED;
        r->control.active=0; r->status_dirty=0; finish_command(r,entry,ticks);
    } else if (known && heartbeat.utc) observe_command(r,frame,ticks);
    return result;
}

/*
 * 隔离证据上报/查验/原子删除状态机：
 *   - 复用 r->batch.messages[2].json 保存当前待确认原件（tl_quarantine_pending），与正常上行批次严格互斥，
 *     通过编译期数组大小断言保证不越界且不增加永久 RAM 开销；
 *   - 状态流转：
 *       0(空闲) -> 仅在正常批次空闲、主队列本轮扫完、备用银行就绪且到点时扫描下一条隔离原件并发送 REPORT -> 1；
 *       1(已报) -> 若已收到匹配回执(p.acked)则原子删页并同步重建主队列 receipt_masks；否则等待 PUBACK 完成后发送 QUERY -> 2；
 *       2(已查) -> 等待回执或 5s 后退出重试窗口（不删除任何原件）。
 *   - 返回 1 表示本次轮询占用隔离通道（上层应跳过正常上行发送），0 表示空闲。
 */
static int quarantine_poll(tl_lock_runtime *r,uint32_t ticks){
 tl_quarantine_pending p;int result;unsigned i,j,old;unsigned char ids[9][16];uint32_t masks[9];
 typedef char fits[(sizeof(tl_quarantine_pending)<=TL_LOCK_JSON_LIMIT)?1:-1];(void)sizeof(fits);
 if(r->quarantine_state){
  if((int32_t)(ticks-r->quarantine_due)<0||tl_client_lock_pending())return 1;
  memcpy(&p,r->batch.messages[2].json,sizeof(p));
  if(p.acked){
   old=r->outbox.count;for(i=0;i<old;i++){memcpy(ids[i],r->outbox.entries[i].source_id,16);masks[i]=r->receipt_masks[i];}
   result=tl_lock_outbox_quarantine_confirm(&r->outbox,p.bank,&p.entry,p.model,p.identity);
   if(result){
    ++r->errors;
    /* 落盘 IO 失败保留 pending 1 秒后重试；若原件已被其他已授权路径确认/搬移或银行身份变化，
     * 不能无限重试同一 pending，退出后 5 秒重新扫描，期间不删除任何原件。 */
    if(result==TL_JOURNAL_IO){r->quarantine_due=ticks+1000;return 1;}
    r->quarantine_state=0;r->quarantine_due=ticks+5000;return 0;
   }
   /* 若删除发生在主银行（bank==0），按 source_id 重建剩余条目的回执位图并复位发送游标。 */
   if(!p.bank){for(i=0;i<r->outbox.count;i++){r->receipt_masks[i]=0;for(j=0;j<old;j++)if(!memcmp(ids[j],r->outbox.entries[i].source_id,16))r->receipt_masks[i]=masks[j];}r->outbox_cursor=0;}
   r->quarantine_state=0;r->quarantine_due=ticks+1000;return 0;
  }
  if(r->quarantine_state==1){
   if(tl_quarantine_query(&p,&r->batch.messages[0])<0){++r->errors;return 1;}
   if(tl_client_submit_lock(&r->batch.messages[0])==1)r->quarantine_state=2;
   return 1;
  }
  r->quarantine_state=0;r->quarantine_due=ticks+5000;return 0;
 }
 if(r->batch.count||r->published||!r->outbox.reserves_ready||r->outbox_cursor<r->outbox.count||(int32_t)(ticks-r->quarantine_due)<0)return 0;
 result=tl_quarantine_prepare(&r->outbox,&r->quarantine_cursor,&p,&r->batch.messages[0]);
 if(result<0){++r->errors;r->quarantine_due=ticks+5000;return 0;}
 if(result==1&&tl_client_submit_lock(&r->batch.messages[0])==1){memcpy(r->batch.messages[2].json,&p,sizeof(p));r->quarantine_state=1;return 1;}
 r->quarantine_due=ticks+1000;return 0;
}

/* 平台隔离回执回调：核对当前待确认原件的来源 ID/模型/身份/SHA256，全部一致后仅置内存 acked=1 待轮询安全删页。 */
int tl_lock_runtime_quarantine_receipt(void *context,const char *body,size_t n){
 tl_lock_runtime *r=context;tl_quarantine_pending p;
 if(!r||!r->initialized||!r->quarantine_state)return -1;
 memcpy(&p,r->batch.messages[2].json,sizeof(p));if(tl_quarantine_match(&p,body,n))return -1;
 p.acked=1;memcpy(r->batch.messages[2].json,&p,sizeof(p));return 0;
}
/*
 * 条件编译块 TL_STORAGE_DIAGNOSTICS：周期性存储与运行态遥测日志上报（TL_MQTT_RUNTIME_LOG）。
 * 仅在系统完全空闲（无在途命令、无待发上行批次、无隔离通道占用、无在途 MQTT）且 MQTT 在线时每 60s 触发一次，
 * 复用 r->batch.messages[0] 拼装 JSON，不包含任何凭据、密码或原始业务负载：
 *   - 基础字段：三银行 main/archive/overflow 的 count/generation；
 *   - TL_STACK_WATERMARK  ：附 stackWritten 主栈写入下界（字节）；
 *   - TL_COMMAND_FORENSICS：附 journal 代际/总数/PENDING/UNKNOWN/UNKNOWN_OPEN、reply_taint 与 A2 计数/末值；
 *   - TL_UART_DIAGNOSTICS ：解包 tl_board_uart[0..15] 分类诊断字（有效帧/心跳/A2/组帧错/未知命令/CRC/方向/长度/状态/Path8/Path5/未知Path/末次未知帧）；
 *   - TL_TX_DIAGNOSTICS   ：附命令串口发送帧数、总字节数及末次命令/长度/低 16 位 tick。
 */
#ifdef TL_STORAGE_DIAGNOSTICS
#ifdef TL_STACK_WATERMARK
extern uint32_t tl_board_stack_written(void);
#endif
static void storage_log_poll(tl_lock_runtime *r,uint32_t ticks)
{
    tl_lock_bank_status b[3]; char id[37],boot[37]; int n;
#ifdef TL_COMMAND_FORENSICS
    unsigned i,pending=0,unknown=0,unknown_open=0;
#endif
    tl_lock_message *message=&r->batch.messages[0];
    if(r->control.active || r->batch.count || r->published || r->quarantine_state ||
       tl_client_lock_pending() || !tl_client_is_online() ||
       (int32_t)(ticks-r->diagnostic_due)<0 || r->diagnostic_sequence==0xffffffffu) return;
    r->diagnostic_due=ticks+60000;
    if(tl_lock_outbox_bank_status(&r->outbox,b) || tl_client_next_id(NULL,id)) { ++r->errors; return; }
    tl_uuid_format(r->diagnostic_boot,boot);
#ifdef TL_COMMAND_FORENSICS
    if(!r->journal.ready || r->journal.count>TL_JOURNAL_LIMIT) { ++r->errors; return; }
    for(i=0;i<r->journal.count;++i) {
        const tl_journal_entry *e=&r->journal.entries[i];
        if(e->state==TL_CTL_PENDING) ++pending;
        if(e->state==TL_CTL_UNKNOWN) { ++unknown; if(e->operation==TL_CTL_OPEN) ++unknown_open; }
    }
#endif
    n=snprintf(message->json,sizeof(message->json),
        "{\"messageId\":\"%s\",\"bootId\":\"%s\",\"entries\":[{\"sequence\":\"%lu\",\"uptimeMs\":\"%lu\",\"occurredAt\":null,\"level\":\"INFO\",\"component\":\"storage\",\"message\":\"main=%u/%lu archive=%u/%lu overflow=%u/%lu"
#ifdef TL_STACK_WATERMARK
        " stackWritten=%lu"
#endif
#ifdef TL_COMMAND_FORENSICS
        " journal=%lu/%u/%u/%u/%u taint=%lu ack=%lu/%lu"
#endif
#ifdef TL_UART_DIAGNOSTICS
        " uart=f%lu/h%lu/a%lu fr=%lu unk=%lu crc=%lu dir=%lu len=%lu sta=%lu p8=%lu/%lu p5=%lu up=%lu last=%lu/%lu/%lu@%lu"
#ifdef TL_TX_DIAGNOSTICS
        " tx=%lu/%lu txl=%lu/%lu@%lu"
#endif
#endif
        "\"}]}",
        id,boot,(unsigned long)(r->diagnostic_sequence+1),(unsigned long)ticks,
        b[0].count,(unsigned long)b[0].generation,b[1].count,(unsigned long)b[1].generation,
        b[2].count,(unsigned long)b[2].generation
#ifdef TL_STACK_WATERMARK
        ,(unsigned long)tl_board_stack_written()
#endif
#ifdef TL_COMMAND_FORENSICS
        ,(unsigned long)r->journal.generation,r->journal.count,pending,unknown,unknown_open,
        (unsigned long)r->control.reply_taint,(unsigned long)tl_board_uart[7],(unsigned long)tl_board_uart[8]
#endif
#ifdef TL_UART_DIAGNOSTICS
        ,(unsigned long)tl_board_uart[0],(unsigned long)tl_board_uart[1],(unsigned long)tl_board_uart[7],
        (unsigned long)tl_board_uart[2],
        (unsigned long)(tl_board_uart[10]&0xffffu),(unsigned long)(tl_board_uart[9]&0xffffu),
        (unsigned long)(tl_board_uart[9]>>16),(unsigned long)(tl_board_uart[10]>>16),
        (unsigned long)(tl_board_uart[11]&0xffffu),
        (unsigned long)(tl_board_uart[12]&0xffffu),(unsigned long)(tl_board_uart[12]>>16),
        (unsigned long)(tl_board_uart[13]&0xffffu),(unsigned long)(tl_board_uart[11]>>16),
        (unsigned long)(tl_board_uart[14]&0xffu),(unsigned long)((tl_board_uart[14]>>8)&0xffffu),
        (unsigned long)((tl_board_uart[14]>>24)&1u),(unsigned long)tl_board_uart[15]
#ifdef TL_TX_DIAGNOSTICS
        ,(unsigned long)r->control.tx_frames,(unsigned long)r->control.tx_bytes,
        (unsigned long)(r->control.tx_last&0xffu),(unsigned long)((r->control.tx_last>>8)&0xffu),
        (unsigned long)((r->control.tx_last>>16)&0xffffu)
#endif
#endif
        );
    if(n<0 || (size_t)n>=sizeof(message->json)) { ++r->errors; return; }
    message->size=(size_t)n; message->kind=TL_MQTT_RUNTIME_LOG;
    if(tl_client_submit_lock(message)==1) ++r->diagnostic_sequence;
}
#endif

/*
 * 运行时主轮询调度（主循环非阻塞周期调用）：
 *   阶段 1：检测消抖门磁变化并可靠持久化为纯传感器来源（sensor=1）；
 *   阶段 2（TL_DOOR_CONFIRMATION）：若存在 9s 窗口内的待决 OPEN/CLOSE，且门态相对下发基线
 *           产生匹配方向的唯一跃迁且门磁事件已落盘，则直接完成命令；
 *   阶段 3：推进在途串口命令超时轮询，超时转 UNKNOWN 并同步持久化与上报结果未知；
 *   阶段 4：驱动隔离证据通道（若占用隔离发送则本次直接返回，与正常上行互斥）；
 *   阶段 5：空闲时每 1s 执行三银行搬移维护，若主队列代际变化则按 source_id 重映射回执位图并复位游标；
 *   阶段 6：扫描 receipt_masks，若某条来源的全部预期消息均已收到平台业务入库回执，自动原子删除该来源；
 *   阶段 7：推进单在途 MQTT 上行批次发送（published: 0->1 提交消息；1->2 PUBACK 后主动补查业务回执；2->0 切下一条），
 *           一轮扫完后等待 30s 启动下一轮重放，并为新建批次登记 receipt_masks 的预期位与消息类别位；
 *   阶段 8（TL_STORAGE_DIAGNOSTICS）：在完全空闲在线窗口周期上报运行诊断日志。
 */
void tl_lock_runtime_poll(tl_lock_runtime *r, uint32_t ticks, unsigned known, unsigned door)
{
    unsigned active;
    unsigned char raw[16];
    uint32_t clock_tick;
    uint64_t time;
    tl_lock_execution *entry;
#ifdef TL_DOOR_CONFIRMATION
    int door_persisted = 0;
#endif
    if (!r || !r->initialized || known > 1 || door > 1) return;
    r->door_known = known; r->door_open = door; active = r->control.active;
    /* 阶段 1：消抖门磁首知或反转时，用当前可信 UTC 生成纯门磁快照可靠入队。 */
    if (known && r->outbox.ready && (!r->outbox.door_known || r->outbox.door != door)) {
        int pushed;
        time = clock_now(r, &clock_tick);
        if (time >= 1704067200000ULL && time <= 4102444799999ULL &&
            tl_lock_uart_snapshot((uint32_t)(time/1000), 0, 0, door, raw) == 1) {
            pushed = tl_lock_outbox_push_reliable(&r->outbox, raw, 0, 1, tl_client_next_id, NULL);
            if (pushed < 0) ++r->errors;
#ifdef TL_DOOR_CONFIRMATION
            else if (pushed > 0) door_persisted = 1;
#endif
        }
    }
#ifdef TL_DOOR_CONFIRMATION
    /* 阶段 2（门磁确认模式）：仅同一次待决 OPEN/CLOSE、方向匹配（OPEN->1, CLOSE->0）且门磁事件已耐久落盘时完成命令；
     * 串口 ACK 或稳态门磁本身不能替代跃迁证据，超时仍由下方 control_poll 保守终止为 UNKNOWN。 */
    if (active) {
        entry = &r->control.entries[active-1];
        if (entry->state == TL_CTL_PENDING && r->door_baseline_known && known &&
            (uint32_t)(ticks - entry->started_tick) <= 9000 &&
            (entry->plan.operation == TL_CTL_OPEN || entry->plan.operation == TL_CTL_CLOSE) &&
            door != r->door_baseline_open &&
            door == (entry->plan.operation == TL_CTL_OPEN ? 1u : 0u) && door_persisted) {
            entry->observation.result_value = entry->plan.operation == TL_CTL_OPEN ?
                r->heartbeat.unlock_count : 0;
            entry->state = TL_CTL_REPORTED;
            r->control.active = 0; active = 0;
            finish_command(r, entry, ticks);
        }
    }
#endif
    /* 阶段 3：在途命令超时检查（超时转 UNKNOWN，OPEN 置 unresolved_open，同步写日志并上报结果未知）。 */
    if (active) {
        entry = &r->control.entries[active-1];
        if (entry->state == TL_CTL_PENDING || entry->state == TL_CTL_UNKNOWN) {
            unsigned was_pending = entry->state == TL_CTL_PENDING;
            tl_lock_control_poll(&r->control, ticks);
            if (entry->state == TL_CTL_UNKNOWN && entry->plan.operation == TL_CTL_OPEN)
                r->unresolved_open=1;
            if (was_pending && entry->state == TL_CTL_UNKNOWN && entry->plan.operation != TL_CTL_READ_DELAY &&
                tl_lock_journal_result(&r->journal, entry->command_id, TL_CTL_UNKNOWN, 0)) ++r->errors;
            if(was_pending && entry->state==TL_CTL_UNKNOWN &&
               tl_client_unknown_command(entry->command_id,ticks)<0) ++r->errors;
        }
    }
    /* 阶段 4：隔离证据通道调度；若正占用发送通道则跳过本轮正常上行。 */
    if(quarantine_poll(r,ticks))return;
    /* 阶段 5：空闲时每 1 秒执行三银行搬移维护，若主银行代际变更则按 source_id 保留已有回执位图。 */
    if (!r->batch.count && !r->published && r->outbox.reserves_ready &&
        (uint32_t)(ticks-r->maintenance_at)>=1000) {
        unsigned char ids[TL_OUTBOX_LIMIT][16]; uint32_t masks[TL_OUTBOX_LIMIT]; unsigned i,j,old=r->outbox.count; uint32_t generation=r->outbox.generation;
        r->maintenance_at=ticks;
        for(i=0;i<old;++i) { memcpy(ids[i],r->outbox.entries[i].source_id,16); masks[i]=r->receipt_masks[i]; }
        if(tl_lock_outbox_maintenance(&r->outbox)<0) ++r->errors;
        if(generation!=r->outbox.generation) {
            for(i=0;i<r->outbox.count;++i) {
                r->receipt_masks[i]=0;
                for(j=0;j<old;++j) if(!memcmp(ids[j],r->outbox.entries[i].source_id,16)) r->receipt_masks[i]=masks[j];
            }
            r->outbox_cursor=0;
        }
    }
    /* 阶段 6：自动回收已集齐全部预期业务入库回执的主队列来源（每次轮询至多删 1 条以平摊 Flash 擦写耗时）。 */
    if (!r->batch.count && !r->published) {
        unsigned i;
        for(i=0;i<r->outbox.count;++i) {
            unsigned expected=(r->receipt_masks[i]>>8)&7;
            if(expected && (r->receipt_masks[i]&expected)==expected) {
                unsigned char id[16]; memcpy(id,r->outbox.entries[i].source_id,16);
                if(tl_lock_runtime_confirm(r,id)) ++r->errors;
                break;
            }
        }
    }
    /* 阶段 7：驱动单在途上行消息发布与业务回执主动查询（PUBACK 不删源，须依赖平台业务回执确认）。 */
    if (r->published && !tl_client_lock_pending()) {
        if(r->published==1 && r->outbox_cursor<r->outbox.count) {
            const tl_outbox_entry *source=&r->outbox.entries[r->outbox_cursor];
            char id[37],legacy[18]; const char *model=r->outbox.model_version;
            if(r->outbox.mixed_models && !source->reserved) {
                snprintf(legacy,sizeof(legacy),"%u.%u.%u",(unsigned)r->outbox.legacy_model[0],
                    (unsigned)r->outbox.legacy_model[1],(unsigned)r->outbox.legacy_model[2]); model=legacy;
            }
            tl_uuid_format(source->message_ids[r->batch_index],id);
            if(tl_client_query_receipt(id,model,r->batch.messages[r->batch_index].kind?1:0)==1) r->published=2;
        } else { ++r->batch_index; r->published=0; }
    }
    if (r->batch_index < r->batch.count) {
        if (!r->published && tl_client_submit_lock(&r->batch.messages[r->batch_index]) == 1) r->published = 1;
    } else if (r->batch.count) { r->batch.count = r->batch_index = 0; ++r->outbox_cursor; }
    /* 当前批次发完后装载下一条可转换来源；全队扫完则等待 30 秒后从下标 0 开始下一轮重放。 */
    if (!r->batch.count && r->outbox.ready) {
        if (r->outbox_cursor >= r->outbox.count) {
            if (!r->replay_at) r->replay_at = ticks+30000;
            if ((int32_t)(ticks-r->replay_at) >= 0) { r->outbox_cursor = 0; r->replay_at = 0; }
        }
        if (r->outbox_cursor < r->outbox.count) {
            if (tl_lock_outbox_source_batch(&r->outbox, r->outbox_cursor, &r->batch) < 0) {
                ++r->errors; ++r->outbox_cursor;
            } else if(r->batch.count) {
                /* 登记本条来源预期需确认的消息位掩码（bit 8..10）与各消息属性/事件类别位（bit 16..18）。 */
                unsigned i; uint32_t mask=(1u<<r->batch.count)-1u;
                for(i=0;i<r->batch.count;++i) if(r->batch.messages[i].kind) mask|=1u<<(16+i);
                r->receipt_masks[r->outbox_cursor]|=mask<<8&0x700u;
                r->receipt_masks[r->outbox_cursor]|=mask&0x70000u;
            }
        }
    }
#ifdef TL_STORAGE_DIAGNOSTICS
    /* 阶段 8：空闲在线存储与运行态诊断日志上报。 */
    storage_log_poll(r,ticks);
#endif
}

/* 确认删除主队列中指定 source_id：要求当前无在途发送批次，删除成功后平移 receipt_masks 并复位扫描游标。 */
int tl_lock_runtime_confirm(tl_lock_runtime *r, const unsigned char id[16])
{
    int result;
    if (!r || !r->initialized || r->batch.count || r->published) return TL_CTL_BUSY;
    {
        unsigned index;
        for(index=0;index<r->outbox.count;++index) if(!memcmp(r->outbox.entries[index].source_id,id,16)) break;
        result = tl_lock_outbox_confirm(&r->outbox, id);
        if(!result && index<TL_OUTBOX_LIMIT) {
            memmove(r->receipt_masks+index,r->receipt_masks+index+1,(TL_OUTBOX_LIMIT-index-1)*sizeof(uint32_t));
            r->receipt_masks[TL_OUTBOX_LIMIT-1]=0;
        }
    }
    if (!result) { r->outbox_cursor = 0; r->replay_at = 0; }
    return result;
}

/* 消费本机 PC 辅助确认邮箱：先读取并二次校验 seq/ready 防止撕裂，仅当代际匹配时执行删除并最后回写 completed_seq。 */
void tl_lock_runtime_maintain(tl_lock_runtime *r, volatile tl_runtime_confirmation *box)
{
    unsigned i;
    unsigned char id[16];
    uint32_t seq, generation;
    if (!r || !r->initialized || !box || box->ready!=TL_RUNTIME_CONFIRM_READY) return;
    seq=box->seq; generation=box->generation;
    for (i=0;i<16;++i) id[i]=box->source_id[i];
    if (!seq || seq==box->completed_seq || box->seq!=seq || box->ready!=TL_RUNTIME_CONFIRM_READY) return;
    box->ready=0;
    box->result=generation==r->outbox.generation ? tl_lock_runtime_confirm(r,id) : TL_CTL_CONFLICT;
    box->completed_seq=seq;
}

/*
 * 平台普通上行消息业务入库回执回调：
 *   - 解析规范 UUIDv7 后遍历主队列，严格比对每条来源自身归属的物模型版本（含 v5 旧模型槽）；
 *   - 命中第 j 个 message_id 时，复核该槽位确在预期掩码内（bit 8+j）且消息类别（bit 16+j，0属性/1事件）一致，
 *     随后置位 bit j，由下一次空闲轮询在全部预期位齐备后自动删除该来源。
 */
int tl_lock_runtime_receipt(void *context, const char *message, const char *version, unsigned kind)
{
    tl_lock_runtime *r=context; unsigned i,j; unsigned char id[16]; char legacy[18];
    if(!r || !r->initialized || !version || kind>1 || tl_uuid7_parse(message,id,NULL)) return -1;
    for(i=0;i<r->outbox.count;++i) {
        const tl_outbox_entry *e=&r->outbox.entries[i]; const char *model=r->outbox.model_version;
        if(r->outbox.mixed_models && !e->reserved) {
            snprintf(legacy,sizeof(legacy),"%u.%u.%u",(unsigned)r->outbox.legacy_model[0],
                (unsigned)r->outbox.legacy_model[1],(unsigned)r->outbox.legacy_model[2]); model=legacy;
        }
        if(strcmp(model,version)) continue;
        for(j=0;j<3;++j) if(!memcmp(e->message_ids[j],id,16)) {
            if(!(r->receipt_masks[i]&(1u<<(8+j))) || ((r->receipt_masks[i]>>(16+j))&1)!=kind) return -1;
            r->receipt_masks[i]|=1u<<j; return 0;
        }
    }
    return -1;
}
