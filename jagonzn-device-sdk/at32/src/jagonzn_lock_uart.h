/*
 * 文件职责：L2A 层网口板与锁控板 UART 串口协议编解码、心跳解析及 16 字节原始记录构造函数接口。
 * 模块关系：向下接收板级串口驱动（PB6/PB7 UART）的原始字节流，向上为锁控状态机
 * （jagonzn_lock_control）、锁控运行时（jagonzn_lock_runtime）及持久发件箱
 * （jagonzn_lock_outbox / jagonzn_lock_uplink）提供经帧校验的锁控帧、心跳结构、
 * 16 字节原记录/防拆/快照载荷以及网口板下行线帧编码；本模块不直接操作硬件串口或 Flash。
 * 串口线帧格式：[0]=0x55, [1]=0xAA, [2]=方向(1 锁控->网口, 2 网口->锁控),
 * [3]=命令码, [4..5]=小端负载长度(<=280), [6..6+len-1]=负载, [6+len]=前段8位累加校验和。
 */
#ifndef JAGONZN_LOCK_UART_H
#define JAGONZN_LOCK_UART_H
#include "jagonzn_lock_uplink.h"

/*
 * 锁控板上行心跳（命令 0x01）解码结果结构。
 * 说明：原锁控心跳 22 字节；解析器不调用旧配置、升级或开锁处理器。
 * 字段说明：
 * - unlock_count：累计开锁次数（payload[0..3]，小端 uint32）。
 * - utc：锁控板当前 UTC/本地时间秒值（payload[4..7]，小端 uint32；未授时可能为 0）。
 * - ble：锁控蓝牙连接状态（payload[8]，0 未连接，1 已连接）。
 * - path：事件通道号（payload[9] 低 4 位）：0 空闲、1 远程开锁、2 动态密码、3 本地密码、
 *   4 刷卡开锁、5 保留、6 密码试错告警、7 异常开门告警、8 防拆通道。
 * - occurred：事件状态 Sta（payload[9] 高 4 位）：普通 Path 为 0(无)/1(发生)，Path 8 允许 0/1/2。
 * - password_index：密码用户编号（payload[10]，仅 Path 2/3 时有效）。
 * - card：线序大端 4 字节卡号（payload[11..14]，仅 Path 4 时有效）。
 * - ble_mac：6 字节蓝牙 MAC 地址（payload[15..20]）。
 * - version：锁控板固件版本号（payload[21]）。
 */
typedef struct {
    uint32_t unlock_count, utc;
    unsigned ble, path, occurred, password_index;
    unsigned char card[4];
    unsigned char ble_mac[6];
    unsigned version;
} tl_uart_heartbeat;

/*
 * 已通过帧头、方向（1）、长度及累加校验的锁控上行帧结构。
 * 字段说明：
 * - command：命令码（仅输出 0x01 心跳、0xA2 通用 ACK、0x09 延时回复、0x0A 取消报警回复）。
 * - size：payload 中有效负载字节数（0..22）。
 * - payload：已剥离帧头与校验字节的负载数据区。
 */
typedef struct {
    unsigned command, size;
    unsigned char payload[22];
} tl_uart_frame;

/*
 * 固定大小 UART 分类诊断数组字数与共享诊断表。
 * 说明：只保留计数、末次未知命令/长度/校验结果和观测 tick，
 * 不保存任何帧负载、密码或卡号；由解析器单写者更新，不产生控制副作用。
 * 各字布局（16 位分区均采用饱和递增计数，防止回绕掩盖异常）：
 * - 字 0：有效帧计数（低 16 位）；
 * - 字 1：心跳帧（0x01）计数（低 16 位）；
 * - 字 2：组帧错误计数（帧头失配、长度 >280、50ms 空洞截断等，低 16 位）；
 * - 字 3 / 4 / 6：由板级主循环记录的末次有效心跳 unlock_count / UTC / BLE 状态；
 * - 字 5：末次观察心跳的 Path | (Sta << 4)；
 * - 字 7：通用 ACK（0xA2）帧计数（低 16 位）；
 * - 字 8：末次 0xA2 值（负载长度非 1 时记 UINT32_MAX）；
 * - 字 9：低 16 位累加校验错误计数 | 高 16 位方向字节非 1 错误计数；
 * - 字 10：低 16 位未知命令计数 | 高 16 位已知命令长度不符计数；
 * - 字 11：低 16 位心跳状态/BLE 越界错误计数 | 高 16 位未定义 Path 计数；
 * - 字 12：低 16 位 Path8/Sta1 计数 | 高 16 位 Path8/Sta2 计数；
 * - 字 13：低 16 位 Path5 计数 | 高 16 位 0x09/0x0A 回复帧计数；
 * - 字 14：末次未知命令码[7:0] | 长度[23:8] | 校验通过标志[24]；
 * - 字 15：末次未知帧帧头观测时的毫秒 tick。
 */
#define TL_UART_DIAGNOSTIC_WORDS 16
extern volatile uint32_t tl_board_uart[TL_UART_DIAGNOSTIC_WORDS];

/*
 * 逐字节 UART 帧解析状态机上下文。
 * 字段说明：
 * - frame：接收缓冲区（6B 帧头 + 最大 22B 已知负载 + 1B 校验 = 29B）。
 * - used：frame 中已接收的字节数（0..29）。
 * - skip：待跳过字节计数（低 15 位 0x7FFF 为剩余字节数；bit 15 即 0x8000 置位表示未知命令，
 *   跳过期间同步累计校验和并在末字节核验，但不缓存负载）。
 * - last_tick：上一字节到达时的毫秒时基（ms），用于 50ms 帧内空洞截断判定。
 * - skip_sum：未知命令跳过模式下的在线校验和累加器。
 */
typedef struct {
    unsigned char frame[29];
    unsigned used, skip;
    uint32_t last_tick, skip_sum;
} tl_lock_uart;

/*
 * 功能：初始化 UART 逐字节解析状态机，清零全部内部缓冲与跳过状态。
 * 参数：
 * - 参数 1（source）：待初始化的解析器上下文指针（为 NULL 时安全无操作）。
 * 返回值：无。
 * 调用前置：须在首次喂入串口字节前调用。
 */
void tl_lock_uart_init(tl_lock_uart *);

/*
 * 功能：逐字节解析锁控板上行 UART 帧。
 * 说明：解析心跳（0x01）、通用 ACK（0xA2）、回锁查询（0x09）和取消报警回复（0x0A）；
 * 方向错误、长度不符或未知命令的其他帧按长度完整跳过（未知命令仍校验其末尾累加和）；
 * 相邻字节间隔超过 50ms 自动截断丢弃未完成帧。
 * 参数：
 * - 参数 1（source）：解析器状态机上下文指针，不可为 NULL。
 * - 参数 2（byte）：本次从 UART 读到的单个字节。
 * - 参数 3（now）：当前毫秒级单调时基（ms），用于 50ms 截断检测与诊断打点。
 * - 参数 4（out）：完整有效帧输出结构指针，仅在返回 1 时有效，不可为 NULL。
 * 返回值：
 * - 1：成功解析出一帧完整且校验通过的已知上行帧，已写入 out；
 * - 0：仍在收帧/同步帧头中，或已跳过未知/方向异常/长度异常帧；
 * - TL_LOCK_INVALID（-1）：空指针、帧长度超过 280 字节、缓冲越界或校验和错误。
 * 调用前置：source 须先经 tl_lock_uart_init 初始化；应由单一解析任务顺序调用以保证诊断单写者语义。
 */
int tl_lock_uart_frame_byte(tl_lock_uart *, unsigned char, uint32_t, tl_uart_frame *);

/*
 * 功能：将已校验的 0x01 心跳帧解码为结构化的 tl_uart_heartbeat。
 * 参数：
 * - 参数 1（frame）：已通过 tl_lock_uart_frame_byte 输出的帧指针，须满足 command==1 且 size==22。
 * - 参数 2（out）：解码输出结构体指针，不可为 NULL。
 * 返回值：
 * - 1：解码成功（BLE 与 Path/Sta 范围均合法）；
 * - TL_LOCK_INVALID（-1）：空指针、非 22 字节心跳帧、BLE > 1 或 Sta 超出对应 Path 上限。
 * 调用前置：frame 应来自 tl_lock_uart_frame_byte 返回 1 的有效帧。
 */
int tl_lock_uart_heartbeat(const tl_uart_frame *, tl_uart_heartbeat *);

/*
 * 功能：按网口板 -> 锁控板原线格式编码单帧（方向字节固定填 2）。
 * 说明：有界编码网口到锁控板的原线格式；仅编码到输出缓冲，不执行串口发送或自动重试；
 * 允许 payload 与 out 内存重叠（内部使用 memmove 先搬运负载再写帧头）。
 * 参数：
 * - 参数 1（command）：目标命令码，范围 1..255。
 * - 参数 2（payload）：命令负载指针；length > 0 时不可为 NULL。
 * - 参数 3（length）：负载字节数，上限 280。
 * - 参数 4（out）：输出线帧缓冲区指针，不可为 NULL。
 * - 参数 5（capacity）：out 缓冲区容量，须至少为 length + 7（6B 帧头 + 负载 + 1B 校验）。
 * 返回值：
 * - >0：编码成功后的总帧字节数（即 length + 7）；
 * - TL_LOCK_INVALID（-1）：参数越界、空指针或输出容量不足。
 * 调用前置：无特殊状态前置，纯无状态编码函数。
 */
int tl_lock_uart_encode(unsigned, const unsigned char *, size_t, unsigned char *, size_t);

/*
 * 功能：编码网口板周期发往锁控板的 0x01 网络心跳帧（16 字节负载，总长 23 字节）。
 * 说明：原 packed 心跳负载为 16 字节；设备身份按原 main.c 的 MAC 异或派生规则生成，
 * 协议无未知门态编码，因此仅允许在门磁可信（known == 1）时调用。
 * 参数：
 * - 参数 1（mac）：6 字节网口单播 MAC 地址（不可全 0、全 0xFF 或多播地址 mac[0]&1）。
 * - 参数 2（ip）：4 字节当前配置/本机 IPv4 地址，不可为 NULL。
 * - 参数 3（port）：服务端口号（按小端序编码至负载偏移 13..14）。
 * - 参数 4（version）：网络固件线版本号，范围 0..255。
 * - 参数 5（online）：云端/网络在线状态（0 离线，1 在线）。
 * - 参数 6（known）：门磁状态是否可信，必须等于 1，否则拒绝编码。
 * - 参数 7（door）：逻辑门磁状态（0 关门，1 开门）。
 * - 参数 8（out）：输出线帧缓冲区指针，不可为 NULL。
 * - 参数 9（capacity）：out 缓冲区容量，须至少为 23 字节（16 + 7）。
 * 返回值：
 * - 23：编码成功返回完整线帧长度；
 * - TL_LOCK_INVALID（-1）：MAC 非法、known != 1、标志越界或缓冲容量不足。
 * 调用前置：须先通过门磁消抖模块确认门态可信（known == 1）。
 */
int tl_lock_uart_network_heartbeat(const unsigned char [6], const unsigned char [4],
                                   uint16_t, unsigned, unsigned, unsigned, unsigned,
                                   unsigned char *, size_t);

/*
 * 功能：便捷入口——逐字节喂入串口数据并直接解析出 0x01 心跳结构。
 * 说明：返回 1 表示有效心跳、0 表示等待收帧或收到非心跳已知/跳过命令、负数表示帧损坏；
 * 跨 50ms 空洞自动丢弃未完成帧。
 * 参数：
 * - 参数 1（source）：解析器状态机上下文指针。
 * - 参数 2（byte）：单个输入串口字节。
 * - 参数 3（now）：当前毫秒级单调时基（ms）。
 * - 参数 4（out）：输出解码后的心跳结构指针，仅在返回 1 时有效。
 * 返回值：1 解析到有效心跳；0 等待中或非心跳帧；TL_LOCK_INVALID（-1）帧或心跳字段非法。
 * 调用前置：source 须先经 tl_lock_uart_init 初始化。
 */
int tl_lock_uart_byte(tl_lock_uart *, unsigned char, uint32_t, tl_uart_heartbeat *);

/*
 * 功能：将锁控心跳中的业务事件（开锁、密码试错、异常开门）编码为 16 字节原始记录并附 CRC-8。
 * 说明：返回 1 表示有效开锁/试错/异常开门发生、0 表示无对应业务事件、负数表示参数或前置拒绝；
 * 记录对应的唯一来源身份 UUIDv7 由上层发件箱绑定。
 * 参数：
 * - 参数 1（heartbeat）：已解码的锁控心跳指针，不可为 NULL。
 * - 参数 2（known）：当前门磁是否可信（0 或 1；本入口要求 known==1，否则返回 TL_LOCK_INVALID）。
 * - 参数 3（door）：当前逻辑门磁状态（0 关门，1 开门；Path 7 异常开门仅在 door==1 时产出记录）。
 * - 参数 4（raw）：输出 16 字节原始记录缓冲区（含末尾 CRC-8），不可为 NULL。
 * - 参数 5（valid）：输出可选字段有效掩码（0、TL_LOCK_PASSWORD_VALID 或 TL_LOCK_CARD_VALID），非 NULL。
 * 返回值：
 * - 1：产出有效 16 字节事件记录；
 * - 0：当前心跳无对应业务事件（occurred==0、Path 非 1..4/6..7，或 Path 7 且门关闭）；
 * - TL_LOCK_TIME_UNKNOWN（-3）：发生业务事件但心跳 UTC 为 0；
 * - TL_LOCK_INVALID（-1）：参数非法或门态未知（known==0）。
 * 调用前置：适用于时钟与门态均已可信时的标准转换路径。
 */
int tl_lock_uart_record(const tl_uart_heartbeat *, unsigned, unsigned, unsigned char [16], unsigned *);

/*
 * 功能：原始保留编码入口——在时钟未知（utc==0）或门态未知（known==0）时仍按原记录格式编码。
 * 说明：原始保留入口：时钟/门态未知也编码原发生，调用方须在外层发件箱显式标记未知并禁止直接转换上报，
 * 以便隔离存证而不丢失现场事件。
 * 参数：
 * - 参数 1（heartbeat）：已解码的锁控心跳指针，utc 允许为 0（编码后会还原为 0 并重算 CRC-8）。
 * - 参数 2（known）：门磁是否可信（0 或 1；为 0 时内部以 door=1 占位确保 Path 7 也能保留）。
 * - 参数 3（door）：逻辑门磁状态（0 或 1；仅 known==1 时生效）。
 * - 参数 4（raw）：输出 16 字节原始记录缓冲区。
 * - 参数 5（valid）：输出密码/卡号可选字段有效掩码。
 * 返回值：同 tl_lock_uart_record（1 产出原件，0 无事件，TL_LOCK_INVALID 参数非法）。
 * 调用前置：调用方须配合外层隔离标记（sensor 未知标志）落盘，不得直接推送为已确认上行事件。
 */
int tl_lock_uart_record_pending(const tl_uart_heartbeat *, unsigned, unsigned, unsigned char [16], unsigned *);

/*
 * 功能：将锁控心跳中的 Path 8 / Sta 1 防拆事件编码为 16 字节合成防拆记录并附 CRC-8。
 * 说明：本板防拆原始发生时间可未知（utc 允许为 0），状态区 [8..14] 全置 0，留给耐久队列隔离或上报。
 * 参数：
 * - 参数 1（h）：已解码的锁控心跳指针，须满足 path==8 且 occurred==1。
 * - 参数 2（raw）：输出 16 字节记录缓冲区（[0..3] utc、[4..7] unlock_count、[8..14] 0、[15] CRC-8）。
 * 返回值：1 编码成功；TL_LOCK_INVALID（-1）指针为空或非 Path 8/Sta 1 心跳。
 * 调用前置：上层应结合 TL_CTL_TAMPER_NOTICE 资格及专用防拆标志（sensor=4）持久化处理。
 */
int tl_lock_uart_tamper(const tl_uart_heartbeat *, unsigned char [16]);

/*
 * 功能：构造 16 字节状态快照记录（类型码为 0，仅承载 UTC、开锁计数、门态与蓝牙状态）。
 * 参数：
 * - 参数 1（utc）：快照时间 UTC 秒，不可为 0。
 * - 参数 2（count）：累计开锁次数（门磁纯传感器快照可传 0）。
 * - 参数 3（ble）：蓝牙连接状态（0 或 1）。
 * - 参数 4（door）：逻辑门磁状态（0 关门，1 开门）。
 * - 参数 5（raw）：输出 16 字节快照缓冲区（含末尾 CRC-8），不可为 NULL。
 * 返回值：1 构造成功；TL_LOCK_INVALID（-1）空指针、utc==0 或 ble/door 越界。
 * 调用前置：调用方须确认 utc 与门态均已可信。
 */
int tl_lock_uart_snapshot(uint32_t, uint32_t, unsigned, unsigned, unsigned char [16]);
#endif
