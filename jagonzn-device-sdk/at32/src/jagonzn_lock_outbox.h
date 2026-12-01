/*
 * 文件职责：锁具持久化上行队列（Outbox）与三银行（主队列/隔离归档/报警溢出）双页存储接口。
 * 层级归属：L2B 持久化上行存储层，依托 jagonzn_lock_journal 的 1KB 双页抽象实现掉电安全落盘，
 *           并配合 jagonzn_lock_uplink 确定性重建上行 JSON 批次。
 * Flash 分页与容量边界：
 *   - 每个银行独占 2 个 1KB Flash 页（A/B 乒乓写 + 单调代际号 + CRC-32 + 末 4 字节提交标记），
 *     单银行最多保存 TL_OUTBOX_LIMIT(9) 条 96 字节持久化原件（9 * 96 = 864B）。
 *   - 默认 4 页布局仅使用主银行（页 0～1）；PC 布局 3/4 接入备用双银行：
 *     主银行（bank=0，页 0～1）、隔离归档银行（bank=1，页 4～5）、高优先溢出银行（bank=2，页 6～7）。
 * 核心一致性约束：
 *   - 当前来源与其 3 个独立 messageId 先持久落盘，再按原件确定性重建 JSON；MQTT PUBACK 不删除来源，
 *     仅在收到平台业务入库回执或人工核验确认后才删除。
 *   - 队列与设备密钥域（identity_digest）及物模型版本绑定，禁止跨设备/跨密钥静默迁移或重标旧消息。
 */
#ifndef JAGONZN_LOCK_OUTBOX_H
#define JAGONZN_LOCK_OUTBOX_H
#include "jagonzn_lock_journal.h"

/* 单个银行（双页 1KB Flash）可容纳的最大待确认来源原件数量（每条固定 96 字节）。 */
#define TL_OUTBOX_LIMIT 9

/*
 * 单条持久化上行来源原件（内存与 Flash 严格固定 96 字节，编译/打开时强校验 sizeof == 96）。
 * flags 位定义：
 *   bit 0 (1) ：纯门磁传感器来源（sensor & 1）
 *   bit 1 (2) ：入队时的前序门态已知标记（door_known）
 *   bit 2 (4) ：入队时的前序逻辑门态（door）
 *   bit 3 (8) ：入队时门态未知标记（sensor & 2，该条目须隔离，不得正常上报）
 *   bit 4 (16)：合成防拆通知来源（sensor == 4，须满足 v4+ 页、valid==0、raw[8..14]==0）
 */
typedef struct {
    unsigned char source_id[16], message_ids[3][16], raw[16]; /* 来源 UUIDv7、固化的 3 个消息 UUIDv7、16B 原始锁控记录（含 CRC8）。 */
    uint32_t valid, flags, previous_utc, reserved;            /* 字段有效掩码(0..3)、来源与前序门态位标、前序 door_utc、v5 混合模型槽标(0=旧模型,1=新模型)。 */
} tl_outbox_entry;

/* 持久化上行队列主上下文（可附加 archive/overflow 备用银行句柄）。 */
typedef struct {
    tl_journal_storage storage;               /* 主银行（bank=0）双页 Flash 读写擦接口。 */
    tl_outbox_entry entries[TL_OUTBOX_LIMIT]; /* 当前主银行内的全部待确认来源原件。 */
    uint32_t generation;                      /* 主银行当前有效页的单调代际号（0 表示全空未写过）。 */
    unsigned count, active_page, ready;       /* 当前条目数(0..9)、有效页下标(0/1)、是否已成功打开就绪。 */
    /* 与持久页偏移 12～35 字节严格同序（共 24 字节），批量复制保留原 v3 字节合同，禁止调整字段顺序或插入字段。 */
    uint32_t count_known, unlock_count, notice_active, door_known, door, door_utc; /* 计数基线标志、最新开锁计数、活动告警类型(0/13/15)、门态基线标志/值/UTC。 */
    uint32_t count_epoch_utc, tamper_known, tamper_utc, tamper_count;              /* 计数归零纪元 UTC、防拆去重基线标志/UTC/开锁计数。 */
    char model_version[33];                   /* 当前绑定的物模型版本字符串（以 '\0' 结尾）。 */
    unsigned char identity_digest[32];        /* 绑定的设备密钥域 HMAC 身份指纹（防止跨设备/项目迁移）。 */
    uint16_t legacy_model[3];                 /* v5 混合模型页保存的迁移前旧版本三段号（major.minor.patch）。 */
    unsigned mixed_models;                    /* 1 表示当前页处于 v5 混合模型过渡态（含未清空的旧模型原件）。 */
    tl_journal_storage archive_storage, overflow_storage; /* 独立隔离归档银行（bank=1）与报警/关键事件溢出银行（bank=2）存储接口。 */
    unsigned reserves_ready;                  /* 1 表示备用双银行已校验通过并完成接入。 */
} tl_lock_outbox;

/* 单个银行的只读健康快照（用于存储诊断日志及三银行一致性巡检）。 */
typedef struct {
    unsigned count;      /* 该银行当前持久化原件条数（0..TL_OUTBOX_LIMIT）。 */
    uint32_t generation; /* 该银行当前有效页的单调代际号（0 表示全新擦空页）。 */
} tl_lock_bank_status;

/*
 * 功能：只读打开主银行双页，校验魔数/版本/CRC-32/条目合法性/UUID 唯一性，并加载较新代际页。
 *       若双页全为 0xFF 视为空队列就绪（不执行擦写）；若存在损坏或代际冲突则拒绝。
 *       当前来源与其三个独立 messageId 先持久，再重建 JSON；PUBACK 不删除来源。
 * 参数：
 *   1. q      ：待初始化的 outbox 上下文指针。
 *   2. storage：主银行双页 Flash 回调表（read/erase/write 不可为 NULL）。
 * 返回值：0 成功；-1 参数非法或结构体布局不满足字节合同；TL_JOURNAL_IO(-12) 读页失败；
 *         TL_JOURNAL_CORRUPT(-11) 非全空损坏、同代际或半圈代际歧义。
 * 调用前置：启动阶段优先调用，成功后才可调用 model/identity/reserves/push 等其余接口。
 */
int tl_lock_outbox_open(tl_lock_outbox *, const tl_journal_storage *);

/*
 * 功能：绑定或校验队列当前使用的物模型版本；队列非空或处于混合模型态时禁止静默切换版本。
 * 参数：
 *   1. q      ：已打开的 outbox 上下文。
 *   2. version：合法的物模型版本字符串（须通过 tl_mqtt_model_version_valid）。
 * 返回值：0 成功；-1 参数非法或版本格式不合法；TL_LOCK_CONFLICT(-4) 已有非空/混合记录且版本不匹配。
 * 调用前置：须在 tl_lock_outbox_open 之后、tl_lock_outbox_identity / push 之前调用。
 */
int tl_lock_outbox_model(tl_lock_outbox *, const char *);

/*
 * 功能：显式离线模型版本迁移入口；不由初始化或普通置备自动迁移，调用方须绑定最新代际和审查计划。
 *       将当前非空队列切换为 v5 混合模型页：保留旧条目归属旧模型（reserved=0），新入队条目归属新模型（reserved=1）。
 * 参数：
 *   1. q         ：已打开且已绑定设备身份的非空 outbox 上下文（不得已处于混合态）。
 *   2. version   ：目标新物模型版本字符串（须合法且与当前版本不同）。
 *   3. generation：调用方核对过的当前页代际号（须与 q->generation 严格一致且非 0）。
 * 返回值：0 成功并落盘；TL_LOCK_INVALID(-1) 参数或版本非法；TL_LOCK_CONFLICT(-4) 代际不匹配、空队列、
 *         已混合、身份未绑定或版本相同；TL_JOURNAL_IO(-12) 写页失败。
 * 调用前置：离线维护窗口调用，且当前队列不存在未归档的旧混合槽。
 */
int tl_lock_outbox_migrate_model(tl_lock_outbox *, const char *, uint32_t);

/*
 * 功能：按持久来源自身所属的模型版本重建上行消息批次，绝不用当前 RAM 新配置重标旧消息。
 * 参数：
 *   1. q    ：已打开的 outbox 上下文（只读）。
 *   2. index：主队列条目下标（0 ～ q->count - 1）。
 *   3. batch：输出消息批次（调用前清零）。
 * 返回值：>0 生成消息条数（1～3）；TL_LOCK_INVALID(-1) 下标越界、条目需隔离（门态未知/时间越界）或参数非法；
 *         其他负数由 tl_lock_uplink 转换返回。
 * 调用前置：q->ready == 1；若返回 TL_LOCK_INVALID，应交由隔离通道处理而非直接删除原件。
 */
int tl_lock_outbox_source_batch(const tl_lock_outbox *, unsigned, tl_lock_batch *);

/*
 * 功能：将队列绑定到当前设备密钥域身份指纹；非空或已绑定记录不得随 RAM 置备迁到别的设备/项目/密钥。
 *       若当前尚未绑定且队列为空，则写入指纹并原子落盘；若已绑定且指纹相同则幂等返回 0。
 * 参数：
 *   1. q     ：已打开且已设置 model_version 的 outbox 上下文。
 *   2. digest：32 字节设备密钥域 HMAC 摘要（不得全 0）。
 * 返回值：0 成功或已匹配；TL_LOCK_INVALID(-1) 参数非法/未设模型/全 0 摘要；
 *         TL_LOCK_CONFLICT(-4) 与已持久化身份不一致或非空队列首次绑定冲突；TL_JOURNAL_IO(-12) 写页失败。
 * 调用前置：须在 tl_lock_outbox_open 与 tl_lock_outbox_model 之后调用。
 */
int tl_lock_outbox_identity(tl_lock_outbox *, const unsigned char [32]);

/*
 * 功能：校验并将单条锁控记录/门磁边沿/防拆通知持久入队到主银行，执行来源去重与水位推进，
 *       并一次性预分配固化 1 个 source_id 与 3 个 message_id 后原子落盘。
 * 参数：
 *   1. q      ：已打开且已设模型的 outbox 上下文。
 *   2. raw    ：16 字节原始记录（须通过 CRC8 校验）。
 *   3. fields ：可选字段有效性掩码（0..3；sensor==4 时必须为 0）。
 *   4. sensor ：来源类别位标（0=正常锁控记录/快照、1=纯门磁边沿、2=门态未知锁控记录、3=门态未知门磁、4=合成防拆通知）。
 *   5. next   ：UUIDv7 生成回调（用于一次性分配 4 个互不碰撞的 UUIDv7）。
 *   6. context：透传给 next 的上下文指针。
 * 返回值：1 新来源成功持久入队；0 经去重水位判定为重复来源（未写页）；
 *         -1/TL_LOCK_INVALID 参数或记录非法；TL_LOCK_CONFLICT(-4) 计数/防拆乱序或 UUID 碰撞；
 *         TL_LOCK_FULL(-2) 主队列已满；TL_JOURNAL_IO(-12) 写页失败。
 * 调用前置：q->ready == 1 且 q->model_version 已绑定；接入备用银行时推荐改用 tl_lock_outbox_push_reliable。
 */
int tl_lock_outbox_push(tl_lock_outbox *, const unsigned char [16], unsigned, unsigned,
    tl_lock_id_provider, void *);

/*
 * 功能：锁控回到空闲心跳后清除活动告警去重状态（notice_active 归 0），允许后续同类新告警再次入队。
 * 参数：
 *   1. q：已打开的 outbox 上下文。
 * 返回值：0 成功（若原已为 0 则不写页）；-1 参数非法/未就绪；TL_JOURNAL_IO(-12) 写页失败。
 */
int tl_lock_outbox_idle(tl_lock_outbox *);

/*
 * 功能：在空闲心跳时清除 notice_active，并按严格因果条件建立或重置开锁计数去重基线。
 *       仅可信且新鲜（2024～2099）的空闲心跳可建立计数基线；0 计数重置必须严格晚于旧门态时间与旧纪元时间。
 * 参数：
 *   1. q    ：已打开且已设模型的 outbox 上下文。
 *   2. count：空闲心跳携带的锁控累计开锁计数。
 *   3. utc  ：空闲心跳携带的锁控 UTC 秒。
 * 返回值：0 成功（无状态变化时不写页）；-1 参数非法或未就绪/未设模型；TL_JOURNAL_IO(-12) 写页失败。
 */
int tl_lock_outbox_idle_count(tl_lock_outbox *, uint32_t, uint32_t);

/*
 * 功能：按 source_id 从主银行删除已确认入库的来源原件并原子写页。
 *       仅供已核验业务回执或本机辅助调用：调用方须先通过平台回执或历史 API 证明该来源全部消息均已入库。
 * 参数：
 *   1. q ：已打开的 outbox 上下文。
 *   2. id：待删除来源的 16 字节二进制 source_id。
 * 返回值：0 删除并落盘成功；-1/TL_LOCK_INVALID 参数非法或未找到对应 source_id；TL_JOURNAL_IO(-12) 写页失败。
 * 调用前置：调用方须确保当前没有正在发送该条目的在途批次，并在成功后同步调整外部游标与回执掩码。
 */
int tl_lock_outbox_confirm(tl_lock_outbox *, const unsigned char [16]);

/*
 * 功能：人工对账推进开锁计数基线（仅允许保持不变或单步 +1，且时间戳合法且不早于 door_utc）。
 *       人工对账只推进已核实计数基线；来源及消息原件不删除，也不补造旧事件。
 * 参数：
 *   1. q    ：已打开且 count_known==1 的 outbox 上下文。
 *   2. count：已核实的开锁计数（须等于当前 unlock_count 或 unlock_count + 1，防止 uint32 溢出）。
 *   3. utc  ：对账时间（UTC 秒，须在 2024～2099 且 >= q->door_utc）。
 * 返回值：0 成功（计数未变时不写页）；TL_CTL_CONFLICT(-9) 参数/基线/时间/步进校验不满足；TL_JOURNAL_IO(-12) 写页失败。
 */
int tl_lock_outbox_reconcile_count(tl_lock_outbox *, uint32_t, uint32_t);

/*
 * 功能：使用指定物模型版本和持久化条目中的固化 UUIDv7 与前序门态，确定性重建上行消息批次。
 * 参数：
 *   1. entry  ：单条持久化原件指针（若带未知门态 flags&8 或时间超出 2024～2099，返回 TL_LOCK_INVALID）。
 *   2. version：该条目归属的物模型版本字符串。
 *   3. batch  ：输出批次结构（调用开始即清零）。
 * 返回值：>0 生成消息条数（1～3）；TL_LOCK_INVALID(-1) 参数非法或属于须隔离原件；其他负数来自 uplink 转换器。
 * 调用前置：多模型场景下请优先调用 tl_lock_outbox_source_batch，以自动选择该条目对应的准确版本。
 */
int tl_lock_outbox_batch(const tl_outbox_entry *, const char *, tl_lock_batch *);

/*
 * 功能：接入独立的双页隔离归档区（archive）和双页报警溢出区（overflow），并核验其模型与身份域一致性。
 *       调用方显式拥有这些扩展 Flash 分区（如 8 页布局 TLP8）后才允许调用接入。
 * 参数：
 *   1. q       ：已打开且已绑定模型及身份的主 outbox 上下文。
 *   2. archive ：隔离归档银行（bank=1）双页存储接口。
 *   3. overflow：报警/关键事件溢出银行（bank=2）双页存储接口。
 * 返回值：0 接入成功（q->reserves_ready 置 1）；TL_LOCK_CONFLICT(-4) 参数非法、任一银行损坏或模型/身份冲突。
 * 调用前置：须在 tl_lock_outbox_open、model、identity 全部完成后调用。
 */
int tl_lock_outbox_reserves(tl_lock_outbox *, const tl_journal_storage *, const tl_journal_storage *);

/*
 * 功能：执行一次三银行后台维护搬移（两阶段幂等：先落盘目标并读回，再删来源）：
 *       1) 将主银行中门态未知或时间戳异常的待隔离原件搬移到隔离归档银行（archive）；
 *       2) 若主银行有空位，将溢出银行（overflow）队首的关键事件回迁到主银行并同步去重水位。
 * 参数：
 *   1. q：已打开且已接入备用双银行（reserves_ready==1）的 outbox 上下文。
 * 返回值：0 完成本次维护或无需搬移；TL_LOCK_INVALID(-1) 未就绪；TL_LOCK_CONFLICT(-4) 银行身份/原件冲突；
 *         TL_JOURNAL_IO(-12) Flash 读写失败。
 * 调用前置：在运行时无在途上行批次时周期性调用，调用后若 q->generation 变化须重建回执掩码并复位游标。
 */
int tl_lock_outbox_maintenance(tl_lock_outbox *);

/*
 * 功能：带分级保护与溢出回退的可靠入队入口：
 *       普通属性快照在接入备用银行后禁止占用主队列最后 1 个槽位（预留给关键事件）；
 *       高优先事件（防拆 sensor==4、门磁边沿 sensor&1、开锁/试错/异常开门 type 10..15）在主队列满时自动写入溢出银行。
 * 参数：
 *   1. q      ：已打开的 outbox 上下文。
 *   2. raw    ：16 字节原始记录（含 CRC8）。
 *   3. fields ：可选字段有效掩码（0..3）。
 *   4. sensor ：来源类别位标（同 tl_lock_outbox_push）。
 *   5. next   ：UUIDv7 生成回调。
 *   6. context：透传给 next 的上下文指针。
 * 返回值：1 新来源成功持久入队（主银行或溢出银行）；0 判定重复；
 *         TL_LOCK_FULL(-2) 队列满（普通快照触及预留线或主/溢出均满）；其他负数同 push / bank。
 */
int tl_lock_outbox_push_reliable(tl_lock_outbox *, const unsigned char [16], unsigned, unsigned,
    tl_lock_id_provider, void *);

/*
 * 功能：将启动早期暂存来源按已冻结的确定性 UUIDv7 导入独立隔离归档银行（archive）；
 *       保留原始发生字节与时间戳，绝不把导入时间替换成发生时间，并执行跨条目 UUID 冲突校验与幂等判定。
 * 参数：
 *   1. q：已打开且已接入备用双银行的 outbox 上下文。
 *   2. e：待导入的 96 字节早期来源条目（reserved 与 previous_utc 须为 0，flags 仅允许 16 或位 0/位 3 组合，4 个 UUID 须合法且互异）。
 * 返回值：1 导入成功或完全一致原件幂等命中；TL_LOCK_INVALID(-1) 参数/字段/CRC8/UUID 非法；
 *         TL_LOCK_CONFLICT(-4) 银行身份不匹配、同源内容冲突或 UUID 碰撞；TL_LOCK_FULL(-2) 归档区满；TL_JOURNAL_IO(-12) 写页失败。
 * 调用前置：q->reserves_ready == 1。
 */
int tl_lock_outbox_import_early(tl_lock_outbox *,const tl_outbox_entry *);

/*
 * 功能：跨三银行轮询扫描下一条待隔离上报的原始证据：
 *       bank=0 主银行、1 隔离归档银行、2 溢出银行（优先扫描 1 再 0 再 2，共 27 槽位循环）；
 *       其中主/溢出银行仅挑选不能正常转换的原件（门态未知或时间戳超出 2024～2099），隔离银行全部入选。
 * 参数：
 *   1. q     ：已打开且已接入备用双银行的 outbox 上下文。
 *   2. cursor：输入/输出轮询游标（0..26），命中时自动前移至下一槽位。
 *   3. which ：输出命中原件所在银行编号（0=主、1=归档、2=溢出）。
 *   4. entry ：输出命中的 96 字节原件副本。
 *   5. model ：输出该原件实际归属的物模型版本字符串（最多 32 字符 + '\0'）。
 * 返回值：1 找到下一条隔离原件；0 三银行均无待隔离原件；TL_LOCK_INVALID(-1) 参数或未就绪；TL_JOURNAL_IO(-12) 读备用银行失败。
 */
int tl_lock_outbox_quarantine_next(tl_lock_outbox *,unsigned *,unsigned *,tl_outbox_entry *,char [33]);

/*
 * 功能：在精确核对银行编号、完整 96 字节原件、归属模型版本及 32 字节设备身份指纹全部一致后，
 *       从对应银行原子删除已归档的隔离原件；调用者须先验证平台专用持久化隔离回执。
 * 参数：
 *   1. q       ：已打开且已接入备用双银行的 outbox 上下文。
 *   2. which   ：目标银行编号（0=主、1=归档、2=溢出）。
 *   3. entry   ：待删除的 96 字节隔离原件（须与 Flash 中现存条目逐字节一致）。
 *   4. model   ：待核对的归属物模型版本字符串。
 *   5. identity：待核对的 32 字节设备身份指纹（须与 q->identity_digest 一致）。
 * 返回值：0 原子删除成功（若 which==0 同步更新内存中的主上下文）；TL_LOCK_INVALID(-1) 参数/身份非法或未找到 source_id；
 *         TL_LOCK_CONFLICT(-4) 原件内容/模型不匹配或主/溢出银行中该条目已可正常转换；TL_JOURNAL_IO(-12) Flash 读写失败。
 */
int tl_lock_outbox_quarantine_confirm(tl_lock_outbox *,unsigned,const tl_outbox_entry *,const char *,const unsigned char [32]);

/*
 * 功能：只读验证三个银行的有效页完整性、模型版本及设备身份域，并核对主银行内存快照与 Flash 一致；
 *       全部通过后才原子发布三个银行的计数及代际快照。
 * 参数：
 *   1. q     ：已打开且已接入备用双银行的 outbox 上下文（只读）。
 *   2. result：3 元素输出数组，依次对应 [0]=主银行、[1]=隔离归档银行、[2]=溢出银行。
 * 返回值：0 验证通过并写入 result；TL_LOCK_INVALID(-1) 参数非法或未就绪；
 *         TL_LOCK_CONFLICT(-4) 银行身份/模型/主快照不一致；TL_JOURNAL_IO(-12) 任一银行读取或校验失败。
 */
int tl_lock_outbox_bank_status(const tl_lock_outbox *,tl_lock_bank_status [3]);
#endif
