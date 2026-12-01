/*
 * 文件实现概述：L2A 层锁具控制命令计划封装、串行调度、回包状态机与超时收敛实现。
 * 核心状态机与安全约束：
 * 1. 封闭命令映射（tl_lock_control_plan）：严格按原锁控 UART 协议将 13 类高层操作编码为固定
 *    命令码与定长载荷（如 6 位 ASCII 密码转为 24 位大端整数），拒绝静默字节截断。
 * 2. 写前落盘 + 双重时钟校验（tl_lock_control_begin_checked）：先查 RAM 幂等/冲突与 15 秒
 *    新鲜窗口，再执行持久化 reserve；为防止 Flash 擦写阻塞导致过期，reserve 后可经 clock 回调
 *    二次核验新鲜度；最后先占槽再 emit，emit 失败直接置 UNKNOWN 且严禁重试。
 * 3. 无事务号回包 taint 隔离（tl_lock_control_uncertain）：任一未决命令超时或跨重启恢复时，
 *    按通道永久置位 ACK/DELAY/CANCEL 污染位，拒绝把歧义旧回包错配给后续新命令。
 * 4. 确认窗口与 JT808 式门磁确认（TL_DOOR_CONFIRMATION）：默认确认窗口 5000ms；启用门磁确认时，
 *    OPEN/CLOSE 窗口扩展为 9000ms（覆盖人工开门 + 1 秒门磁消抖，且短于平台 10 秒超时），
 *    串口 0xA2 仅记接收事实，最终完结交由运行层门磁跃迁驱动。
 * 5. 旧锁控无 Path1 兼容（tl_lock_control_legacy_remote）：仅在正向 ACK 之后识别连续两帧
 *    unlock_count == baseline_count + 1 且 UTC 递增 1..2 秒的空闲心跳，并复用 controller_ack 存首帧 UTC。
 */
#include "jagonzn_lock_control.h"
#include <string.h>
#include "jagonzn_format.h"

/*
 * 将高层控制请求 tl_lock_request 编码为锁控板 UART 命令计划 tl_lock_plan：
 * - OPEN/CLOSE      -> 0x02(2B): [0]=1, [1]=1(开)/0(关)
 * - READ/SET_DELAY  -> 0x09(3B): [0]=0(读)/1(写), [1]=1, [2]=秒数(读时为0)
 * - CANCEL_ALARM    -> 0x0A(1B): [0]=2
 * - BUZZER / VOICE  -> 0x04(1B) / 0x07(1B): [0]=argument
 * - PASSWORD / CARD -> 0x11(22B): [0]=user_id, [1]=enabled, [2]=1(密码)/2(卡),
 *                      [3..6]=24位大端PIN+0 或 4B卡号, [7]=week_mask, [8..11]=week_time, [12..21]=date_time
 * - REMOVE_PWD/CARD -> 0x12(2B): [0]=1(密码)/2(卡), [1]=user_id
 * - TIME / FACTORY  -> 0x03(6B): calendar[0..5] / 0x08(1B): [0]=1
 */
int tl_lock_control_plan(const tl_lock_protocol *protocol, const tl_lock_request *r, tl_lock_plan *out)
{
    tl_lock_plan plan;
    unsigned i, number = 0;
    if (!out) return TL_LOCK_INVALID;
    memset(out, 0, sizeof(*out));
    if (!protocol || !r || r->operation >= TL_CTL_OPERATION_COUNT) return TL_LOCK_INVALID;
    /* 已实现命令默认开放；授权由平台角色和设备认证处理，RAM位图不再作为第二套权限。 */
    memset(&plan, 0, sizeof(plan)); plan.operation = r->operation;
    switch (r->operation) {
    case TL_CTL_OPEN: case TL_CTL_CLOSE:
        plan.command = 2; plan.size = 2; plan.payload[0] = 1;
        plan.payload[1] = r->operation == TL_CTL_OPEN ? 1 : 0; break;
    case TL_CTL_READ_DELAY: case TL_CTL_SET_DELAY:
        plan.command = 9; plan.size = 3; plan.payload[1] = 1;
        if (r->operation == TL_CTL_SET_DELAY) {
            if (r->argument > 255) return TL_LOCK_INVALID;
            plan.payload[0] = 1; plan.payload[2] = (unsigned char)r->argument;
        } break;
    case TL_CTL_CANCEL_ALARM:
        plan.command = 10; plan.size = 1; plan.payload[0] = 2; break;
    case TL_CTL_BUZZER:
        if (r->argument > 255) return TL_LOCK_INVALID;
        plan.command = 4; plan.size = 1; plan.payload[0] = (unsigned char)r->argument; break;
    case TL_CTL_VOICE:
        if (r->argument > 255) return TL_LOCK_INVALID;
        plan.command = 7; plan.size = 1; plan.payload[0] = (unsigned char)r->argument; break;
    case TL_CTL_PASSWORD: case TL_CTL_CARD:
        /* 平台决定业务有效值；这里只防止超出UART单字节的静默截断。 */
        if (r->user_id > 255 || r->enabled > 255 || r->week_mask > 255) return TL_LOCK_INVALID;
        plan.command = 0x11; plan.size = 22; plan.payload[0] = (unsigned char)r->user_id;
        plan.payload[1] = (unsigned char)r->enabled; plan.payload[2] = r->operation == TL_CTL_PASSWORD ? 1 : 2;
        if (r->operation == TL_CTL_PASSWORD) {
            /* 将 6 位十进制 ASCII PIN 编码为 24 位大端整数写入 payload[3..5]，payload[6] 保持 0。 */
            number = 0;
            for (i = 0; i < 6; ++i) {
                if (r->secret[i] < '0' || r->secret[i] > '9') return TL_LOCK_INVALID;
                number = number * 10 + r->secret[i] - '0';
            }
            plan.payload[3] = (unsigned char)(number >> 16);
            plan.payload[4] = (unsigned char)(number >> 8); plan.payload[5] = (unsigned char)number;
        } else memcpy(plan.payload + 3, r->card, 4);
        plan.payload[7] = (unsigned char)r->week_mask;
        memcpy(plan.payload + 8, r->week_time, 4); memcpy(plan.payload + 12, r->date_time, 10); break;
    case TL_CTL_REMOVE_PASSWORD: case TL_CTL_REMOVE_CARD:
        if (r->user_id > 255) return TL_LOCK_INVALID;
        plan.command = 0x12; plan.size = 2;
        plan.payload[0] = r->operation == TL_CTL_REMOVE_PASSWORD ? 1 : 2;
        plan.payload[1] = (unsigned char)r->user_id; break;
    case TL_CTL_TIME:
        plan.command = 3; plan.size = 6; memcpy(plan.payload, r->calendar, 6); break;
    case TL_CTL_FACTORY:
        plan.command = 8; plan.size = 1; plan.payload[0] = 1; break;
    default: return TL_LOCK_INVALID;
    }
    *out = plan; return 0;
}

/* 解析规范 UUIDv7 文本并提取其 48 位 UTC 毫秒时间戳；time 为 NULL 时返回 -1。 */
int tl_lock_command_time(const char *id, uint64_t *time)
{ return time ? tl_uuid7_parse(id, NULL, time) : -1; }

/* 校验计划的 (operation, command, size) 三元组是否严格匹配封闭命令表，防篡改/错拼。 */
static int plan_valid(const tl_lock_plan *p)
{
    /* 索引顺序严格对应 TL_CTL_OPEN(0) .. TL_CTL_FACTORY(12)。 */
    static const unsigned char codes[] = {2,2,9,9,10,4,7,17,17,18,18,3,8};
    static const unsigned char sizes[] = {2,2,3,3,1,1,1,22,22,2,2,6,1};
    return p && p->operation < TL_CTL_OPERATION_COUNT &&
        p->command == codes[p->operation] && p->size == sizes[p->operation];
}

/* 判定两个命令计划在操作类型、UART 命令码、长度与有效负载内容上是否完全一致。 */
static int equal_plan(const tl_lock_plan *a, const tl_lock_plan *b)
{
    return a->operation == b->operation && a->command == b->command && a->size == b->size &&
        !memcmp(a->payload, b->payload, a->size);
}

/* 清零锁控调度器并设置本次启动的可信时间下界 boot_ms。 */
void tl_lock_control_init(tl_lock_control *control, uint64_t boot)
{
    if (control) { memset(control, 0, sizeof(*control)); control->boot_ms = boot; }
}

/*
 * taint 回复隔离：根据未决操作类型置位对应的无事务号回复污染位。
 * 任何未决操作均污染 0xA2 通用 ACK 通道；读/设延时额外污染 0x09；取消报警额外污染 0x0A。
 */
void tl_lock_control_uncertain(tl_lock_control *control, unsigned operation)
{
    if (!control) return;
    control->reply_taint |= TL_CTL_TAINT_ACK;
    if (operation == TL_CTL_READ_DELAY || operation == TL_CTL_SET_DELAY)
        control->reply_taint |= TL_CTL_TAINT_DELAY;
    if (operation == TL_CTL_CANCEL_ALARM) control->reply_taint |= TL_CTL_TAINT_CANCEL;
}

/*
 * 发起锁控命令的完整核心路径（含持久预留后二次新鲜度校验）：
 * 1. 校验调度器、计划结构、emit 回调与 UUIDv7 签发时间 issued；
 * 2. 扫描 RAM 缓存：同 ID 同计划幂等返回 1 基下标，同 ID 异计划返回 TL_CTL_CONFLICT；
 * 3. 首次时钟与新鲜度检查（合法区间 [2024-01-01, 2099-12-31]、issued > boot_ms、
 *    允许 <= clock_uncertainty_ms 超前、且 now - issued <= 15000ms）；
 * 4. 校验串行无在途（active==0）与 RAM 未满（count < 8），并编码 UART 线帧；
 * 5. 非只读操作（除 TL_CTL_READ_DELAY）必须先调用 reserve 持久落盘，失败直接返回不发串口；
 * 6. 若提供 clock 回调，落盘后重新读取 now/ticks 再次核验 15 秒新鲜窗口；
 * 7. 先占槽记录 command_id、baseline_count、started_tick、started_utc（授时存原目标 issued/1000），
 *    再调用 emit 发送；emit 报错即标记 TL_CTL_UNKNOWN 绝不重试。
 */
int tl_lock_control_begin_checked(tl_lock_control *control, const char *id, const tl_lock_plan *plan,
                          uint64_t now, uint32_t ticks, uint32_t count,
                          tl_lock_reserve reserve, tl_lock_emit emit, tl_lock_clock clock, void *context)
{
    uint64_t issued;
    unsigned i;
    unsigned char frame[29];
    int length;
    tl_lock_execution *entry;
    if (!control || control->count > TL_CTL_CACHE_SIZE || !plan_valid(plan) || !emit ||
        tl_lock_command_time(id, &issued)) return TL_LOCK_INVALID;
    /* RAM 缓存幂等/冲突检查：同 ID 同计划直接回放已有槽位，不重复 reserve 或 emit。 */
    for (i = 0; i < control->count; ++i) if (!strcmp(control->entries[i].command_id, id))
        return equal_plan(&control->entries[i].plan, plan) ? (int)i + 1 : TL_CTL_CONFLICT;
    /* 首次新鲜度校验：限制时间域 [2024-01-01, 2099-12-31]、晚于启动时刻且在 15 秒窗口内。 */
    if (control->clock_uncertainty_ms > 1000 || control->boot_ms < 1704067200000ULL || now > 4102444799999ULL ||
        now < control->boot_ms || issued > 4102444799999ULL || issued <= control->boot_ms || issued > now+control->clock_uncertainty_ms ||
        (issued <= now && now-issued > 15000)) return TL_CTL_EXPIRED;
    /* 锁控串口严格单在途串行执行，避免无事务号回包相互交叉。 */
    if (control->active) return TL_CTL_BUSY;
    if (control->count == TL_CTL_CACHE_SIZE) return TL_LOCK_FULL;
    length = tl_lock_uart_encode(plan->command, plan->payload, plan->size, frame, sizeof(frame));
    if (length < 0) return TL_LOCK_INVALID;
    /* 除只读查延时外，所有会产生副作用的命令必须先持久登记成功才允许触碰串口。 */
    if (plan->operation != TL_CTL_READ_DELAY && (!reserve || reserve(context, id, plan))) return TL_CTL_PERSIST_FAILED;
    /* 擦页/写后读回可能很慢：最后一次新鲜度校验必须在持久登记之后、发UART之前。 */
    if (clock) {
        now = clock(context, &ticks);
        if (now < control->boot_ms || now > 4102444799999ULL || issued > now+control->clock_uncertainty_ms ||
            (issued <= now && now-issued > 15000)) return TL_CTL_EXPIRED;
    }
    /* 先占槽再发送：发送函数报错可能已经写了部分串口，禁止再次发送。 */
    entry = &control->entries[control->count++]; memset(entry, 0, sizeof(*entry));
    strcpy(entry->command_id, id); entry->plan = *plan; entry->baseline_count = count;
    entry->started_tick = ticks; control->active = control->count;
    /* 授时命令以原签发 UTC 秒作为目标基准，其余命令记录实际发送 UTC 秒。 */
    entry->observation.started_utc=(uint32_t)((plan->operation==TL_CTL_TIME ? issued : now)/1000);
    if (emit(context, frame, (size_t)length)) entry->state = TL_CTL_UNKNOWN;
#ifdef TL_TX_DIAGNOSTICS
    /* 记录发送诊断计数与元数据（命令码、总长、低 16 位 tick），绝不保存明文负载。 */
    ++control->tx_frames;
    control->tx_bytes += (uint32_t)length;
    control->tx_last = (uint32_t)plan->command | ((uint32_t)length << 8) | ((ticks & 0xffffu) << 16);
#endif
    return (int)control->count;
}

/* 不带写后二次时钟复核回调的便捷入口，转发至 tl_lock_control_begin_checked。 */
int tl_lock_control_begin(tl_lock_control *control, const char *id, const tl_lock_plan *plan,
    uint64_t now, uint32_t ticks, uint32_t count, tl_lock_reserve reserve, tl_lock_emit emit, void *context)
{
    return tl_lock_control_begin_checked(control, id, plan, now, ticks, count, reserve, emit, NULL, context);
}

/*
 * 计算命令确认等待窗口（ms）：
 * - 开启 TL_DOOR_CONFIRMATION（JT808 式门磁跃迁确认）时，OPEN/CLOSE 为 9000ms，其余操作为 5000ms；
 * - 未开启时所有操作统一为 5000ms。
 */
#ifdef TL_DOOR_CONFIRMATION
/* 开/关锁等待门磁跃迁，窗口须覆盖人工操作与1秒门磁消抖，但仍短于平台10秒超时。 */
static uint32_t confirm_window(const tl_lock_execution *entry)
{
    return (entry->plan.operation == TL_CTL_OPEN || entry->plan.operation == TL_CTL_CLOSE) ? 9000u : 5000u;
}
#else
#define confirm_window(entry) 5000u
#endif

/*
 * 根据到达的锁控上行帧推进当前在途（active）命令的状态机：
 * - 返回 1：达到明确事实终态 TL_CTL_REPORTED（active 清 0）；
 * - 返回 2：仅收到可信接收回执 TL_CTL_RECEIVED（active 清 0，物理效果仍未知）；
 * - 返回 3：SET_DELAY 收到正向确认，要求上层补发一次只读 0x09 查询读回校验；
 * - 返回 0：未触发终结（非相关帧、通道已污染、仅更新 ACK 或超时已交由 poll 收敛）。
 */
int tl_lock_control_observe(tl_lock_control *control, const tl_uart_frame *frame, uint32_t now)
{
    tl_lock_execution *entry;
    tl_uart_heartbeat heartbeat;
    if (!control || !frame || !control->active || control->active > control->count ||
        control->count > TL_CTL_CACHE_SIZE) return 0;
    entry = &control->entries[control->active - 1];
    if (entry->state != TL_CTL_PENDING) return 0;
#ifdef TL_DOOR_CONFIRMATION
    /* OPEN/CLOSE只由运行层的新鲜门磁跃迁完成；A2/Path1仅记录接收事实。 */
    if ((entry->plan.operation == TL_CTL_OPEN || entry->plan.operation == TL_CTL_CLOSE) &&
        frame->command != 9 && frame->command != 10) {
        if (frame->command == 0xA2 && frame->size == 1)
            entry->controller_ack = frame->payload[0] ? 2u : 1u;
        return 0;
    }
#endif
    /* 超过确认窗口的迟到帧不可再用于确认，立即转交 poll 保守终止并置位 taint。 */
    if ((uint32_t)(now - entry->started_tick) > confirm_window(entry)) {
        tl_lock_control_poll(control, now); return 0;
    }
    /* 分支 1：处理锁控通用 ACK（0xA2，1 字节：0 为 RT_OK 正向确认，非 0 为负向错误码）。 */
    if (frame->command == 0xA2 && frame->size == 1) {
        if (control->reply_taint & TL_CTL_TAINT_ACK) return 0;
        /* 无事务号的ACK不生成动作终态；延时发一次只读核验，授时等新心跳。
         * OPEN继续等待新Path1，其他操作维持原来的结果未知语义。 */
        if(entry->controller_ack==3) return 0; /* 已发读回，不因重复ACK再查询。 */
        if((entry->plan.operation==TL_CTL_OPEN || entry->plan.operation==TL_CTL_CLOSE) && entry->controller_ack) {
            if(frame->payload[0]) entry->controller_ack=2;
            return 0; /* 保留首次ACK次序；迟到的正ACK不能覆盖先到的负ACK。 */
        }
        entry->controller_ack = frame->payload[0] == 0 ? 1 : 2;
        if(!frame->payload[0] && entry->plan.operation==TL_CTL_SET_DELAY) {
            entry->controller_ack=3; return 3;
        }
        if(entry->plan.operation==TL_CTL_TIME) return 0;
        if (!frame->payload[0] && entry->plan.operation==TL_CTL_CLOSE) {
            /* 旧锁控协议的RT_OK确认关锁命令已执行；它不等于独立锁舌位置传感器读数。 */
            entry->observation.result_value=0; entry->state=TL_CTL_REPORTED;
            control->active=0; return 1;
        }
        if (!frame->payload[0] && entry->plan.operation!=TL_CTL_OPEN &&
            entry->plan.operation!=TL_CTL_READ_DELAY) {
            entry->state=TL_CTL_RECEIVED; control->active=0; return 2;
        }
        return 0;
    }
    /* 分支 2：SET_DELAY 若直接先收到 0x09(1B) 回复且尚未发起读回，仍要求补发一次只读 0x09 核验。 */
    if(frame->command==9 && frame->size==1 && entry->plan.operation==TL_CTL_SET_DELAY &&
       entry->controller_ack!=3) {
        if (control->reply_taint & TL_CTL_TAINT_DELAY) return 0;
        entry->controller_ack=3; return 3;
    }
    /* 分支 3：取消报警回复（0x0A，0B 或 1B 为 0），按接收回执终结（物理消警状态未知）。 */
    if (frame->command==10 && entry->plan.operation==TL_CTL_CANCEL_ALARM &&
         (!frame->size || (frame->size==1 && !frame->payload[0]))) {
        if (control->reply_taint & TL_CTL_TAINT_CANCEL) return 0;
        entry->state=TL_CTL_RECEIVED; control->active=0; return 2;
    }
    /* 分支 4：可产生明确事实终态（TL_CTL_REPORTED）的证据匹配。 */
    if (frame->command == 9 && frame->size == 1 && (entry->plan.operation == TL_CTL_READ_DELAY ||
         (entry->plan.operation==TL_CTL_SET_DELAY && entry->controller_ack==3 && frame->payload[0]==entry->plan.payload[2]))) {
        /* 读延时直接采信未污染 0x09 值；设延时须在只读回查后读回值与目标秒数完全一致。 */
        if (control->reply_taint & TL_CTL_TAINT_DELAY) return 0;
        entry->observation.result_value = frame->payload[0]; entry->state = TL_CTL_REPORTED;
    } else if(entry->plan.operation==TL_CTL_TIME && entry->controller_ack==1 &&
              tl_lock_uart_heartbeat(frame,&heartbeat)==1 &&
              (uint32_t)(heartbeat.utc-entry->observation.started_utc-(now-entry->started_tick)/1000+1)<=2) {
        /* 授时须先收正 ACK，再在后续心跳中观测到 UTC 落在目标值 + 已耗时 [-1s, +1s] 容差内；
         * 确认的是授时后观测值，不把它提升为相对平台的一秒精度资格。 */
        entry->observation.result_value=0; entry->state=TL_CTL_REPORTED;
    } else if (entry->plan.operation == TL_CTL_OPEN &&
               tl_lock_uart_heartbeat(frame, &heartbeat) == 1 && heartbeat.occurred &&
               heartbeat.path == 1 && heartbeat.unlock_count != entry->baseline_count &&
               heartbeat.utc && (uint32_t)(heartbeat.utc-entry->observation.started_utc+1)<=7 &&
               (int32_t)(heartbeat.unlock_count - entry->baseline_count) > 0) {
        /* 非门磁确认模式下，OPEN 由 Path=1/Sta=1 心跳、计数正增长及 [-1s, +6s] 时间窗确认。 */
        entry->observation.result_value = heartbeat.unlock_count; entry->state = TL_CTL_REPORTED;
    } else return 0;
    control->active = 0; return 1;
}

/*
 * 旧锁控远程开锁无 Path 1 兼容识别器：
 * 适用场景：部分旧版锁控板收到远程开锁后回 0xA2(0) 并使 unlock_count 加 1，但心跳维持 Path=0/Sta=0。
 * 识别策略：
 * - 仅允许在途 PENDING OPEN 且已收正向 ACK（controller_ack == 1 或已记录首帧有效 UTC >= 1704067200）；
 * - 期间若出现任何非 Path 1 事件、计数跳变超过 +1 或回退，立即置 controller_ack = 2 使关联永久失效；
 * - 确认窗口及 UTC 合理范围内，首帧观测到 baseline_count + 1 时把该帧 UTC 存入 controller_ack 并返回 0；
 * - 再次观测到同一 baseline_count + 1 且 UTC 较首帧增长 1..2 秒时返回 1，交由运行层先落盘再完结。
 */
#if !defined(TL_NATIVE_V2_SHARED_ABI) || defined(TL_BOOT_SHARED_VALIDATORS)
int tl_lock_control_legacy_remote(tl_lock_control *control,const tl_uart_heartbeat *h,uint32_t now)
{
    tl_lock_execution *e;
    if(!control || !h || !control->active || control->active>control->count) return 0;
    e=&control->entries[control->active-1];
    if(e->plan.operation!=TL_CTL_OPEN || e->state!=TL_CTL_PENDING) return 0;
    if(h->occurred) {
        if(h->path!=1) e->controller_ack=2; /* 本地来源或告警发生使无路径关联失效。 */
        return 0;
    }
    /* 只采纳 Path=0 空闲心跳，且必须已处于正向 ACK(1) 或首帧 UTC 已登记(>=2024-01-01)态。 */
    if(h->path || (e->controller_ack!=1 && e->controller_ack<1704067200u)) return 0;
    /* 严格要求单次 +1 计数增长（防止 uint32 溢出）；出现异常计数跳变或计数回退即刻撤销关联。 */
    if(e->baseline_count==0xffffffffu || h->unlock_count!=e->baseline_count+1) {
        if(h->unlock_count!=e->baseline_count || e->controller_ack>=1704067200u) e->controller_ack=2;
        return 0;
    }
    /* 校验仍在确认窗口内、心跳 UTC 处于 [2024-01-01, 2099-12-31] 且在发命令后 [-1s, +6s] 区间内。 */
    if((uint32_t)(now-e->started_tick)>confirm_window(e) ||
       (uint32_t)(h->utc-1704067200u)>2398377599u ||
       (uint32_t)(h->utc-e->observation.started_utc+1)>7) return 0;
    if(e->controller_ack==1) {
        /* 首帧单次递增：复用 controller_ack 记录该帧 UTC 秒，等待下一秒稳定心跳二次确认。 */
        e->controller_ack=h->utc; return 0;
    }
    /* 二次确认：两帧均保持 baseline_count + 1 且心跳 UTC 前进 1..2 秒。 */
    return h->utc>e->controller_ack && h->utc-e->controller_ack<=2;
}
#endif

/*
 * 周期超时轮询：若在途命令已超过 confirm_window 仍未达成终态，
 * 立即将其置为 TL_CTL_UNKNOWN、调用 tl_lock_control_uncertain 置位回复污染掩码并释放 active 槽。
 */
void tl_lock_control_poll(tl_lock_control *control, uint32_t now)
{
    if (control && control->active && control->active <= control->count && control->count <= TL_CTL_CACHE_SIZE &&
        (uint32_t)(now - control->entries[control->active - 1].started_tick) >
            confirm_window(&control->entries[control->active - 1])) {
        tl_lock_execution *entry = &control->entries[control->active - 1];
        entry->state = TL_CTL_UNKNOWN;
        tl_lock_control_uncertain(control, entry->plan.operation);
        control->active = 0;
    }
}
