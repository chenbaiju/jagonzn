/*
 * 文件职责：L3A 基于 CH395 Socket1 的启动签名授时非阻塞传输状态机头文件。
 * 所属层级：L3A 自主启动网络授时传输层，由 jagonzn_startup_session 驱动。
 * 硬件与外部库依赖：
 *   - CH395 Socket1 硬件通道（板级通过 jagonzn_board_port.h 访问，主机测试通过 TL_TIME_CH395_HOST 桩测试）；
 *   - 签名授时 HTTP 编解码器（jagonzn_time_http.h）与长效配置（jagonzn_long_config.h）。
 * Socket0 / Socket1 互斥契约：
 *   - 专用于启动阶段 Socket1；调用前必须保证 Socket0 处于关闭态，因为 Socket1（起始块 0 占 8 块收、块 8 占 8 块发）
 *     与 Socket0（起始块 0 占 16 块收、块 16 占 16 块发）共享 CH395 片内缓冲池；
 *   - 无论授时成功、失败还是被主动取消，均立刻关闭 Socket1 后再允许 MQTT 接管 Socket0；本模块绝不复位 MCU 或 CH395。
 */
#ifndef TL_TIME_CH395_H
#define TL_TIME_CH395_H
#include "jagonzn_long_config.h"

/*
 * 结构体：tl_time_ch395
 * 用途：CH395 Socket1 单次 HTTP 签名授时交互的非阻塞状态机上下文。
 * 字段说明：
 *   - request         ：已编码待发送的 HTTP/1.1 POST 请求报文缓冲区（上限 320 字节）。
 *   - response        ：流式累积接收到的 HTTP 响应原始字节缓冲区（上限 512 字节）。
 *   - challenge       ：当前活跃会话绑定的 80 字节授时挑战副本（用于检测上层是否切换了新挑战）。
 *   - request_size    ：request 中待发送的有效字节长度。
 *   - response_size   ：response 中当前已累积接收的字节长度。
 *   - started         ：发起本次 Socket1 连接时的单调毫秒时间戳（用于 900ms 会话总超时限制）。
 *   - phase           ：状态机阶段（0=空闲未建链；1=已发 TCP 连接请求待 SINT_STAT_CONNECT；2=已发 HTTP 请求待完整响应）。
 *   - source_sequence ：动态源端口递增值（映射为 49152..65535，避免重连命中服务器 TIME_WAIT 四元组）。
 */
typedef struct {
 unsigned char request[320],response[512],challenge[80];
 size_t request_size,response_size;uint32_t started;unsigned phase,source_sequence;
} tl_time_ch395;

/* 专用于启动阶段socket1；调用前必须保证socket0关闭，独占共享CH395缓冲区。
 * 完成/失败均关闭socket1，之后才允许MQTT接管。绝不复位MCU/芯片。 */

/*
 * 功能：清零初始化 CH395 Socket1 授时状态机结构体（纯内存复位，不访问硬件）。
 * 参数：
 *   1. 第 1 参数（tl_time_ch395 *）：状态机实例指针（为 NULL 时安全忽略）。
 * 返回值：无。
 * 调用前置：首次使用状态机前调用；若已有未关闭的硬件 Socket1，应先调用 tl_time_ch395_cancel。
 */
void tl_time_ch395_init(tl_time_ch395 *);

/*
 * 功能：主动取消当前进行中的授时会话；若 phase 非 0 则立即关闭 CH395 Socket1 并复位 phase = 0。
 * 参数：
 *   1. 第 1 参数（tl_time_ch395 *）：状态机实例指针（为 NULL 或空闲态时无硬件操作）。
 * 返回值：无。
 * 调用前置：在启动会话完成交接、失败退避或即将移交 Socket0 给 MQTT 前必须调用。
 */
void tl_time_ch395_cancel(tl_time_ch395 *);

/*
 * 功能：非阻塞推进一次 CH395 Socket1 HTTP 签名授时状态机（建链 -> 发 80B 挑战请求 -> 收并解析 160B 签名响应）。
 * 1返回签名响应，0等待，-1失败；失败后由启动协调器退避并生成新挑战。
 * 参数：
 *   1. 第 1 参数（tl_time_ch395 *）：授时状态机实例指针，不可为 NULL。
 *   2. 第 2 参数（const tl_long_config *）：已验证的长效配置指针（提供目标 IP、time_port、hostname），不可为 NULL。
 *   3. 第 3 参数（const unsigned char [80]）：当前 80 字节授时请求挑战；活跃期间若与已发起挑战不一致则中止并返回 -1。
 *   4. 第 4 参数（uint32_t ticks）：当前单调毫秒时间戳（用于 900ms 端到端超时控制）。
 *   5. 第 5 参数（unsigned socket0_closed）：Socket0 互斥标志（非 0 表示 Socket0 已关闭；为 0 时拒绝操作并立即关闭 Socket1 返回 -1）。
 *   6. 第 6 参数（unsigned char [160]）：输出缓冲区；仅在返回 1 时写入完整的 160 字节签名授时响应，不可为 NULL。
 * 返回值：
 *   -  1：已成功接收并通过 HTTP 校验提取 160 字节签名响应，且已关闭 Socket1 复位状态机；
 *   -  0：仍在等待 TCP 建链或完整 HTTP 响应数据到达；
 *   - -1：参数非法、Socket0 未关闭、网络/PHY 故障、900ms 超时、挑战变更、对端断开或 HTTP 解析失败（已关闭 Socket1）。
 * 调用前置：须确保 CH395 已初始化并取得有效 IP，且全局事件循环不得同时消费 Socket1 中断。
 */
int tl_time_ch395_poll(tl_time_ch395 *,const tl_long_config *,const unsigned char challenge[80],
                       uint32_t ticks,unsigned socket0_closed,unsigned char response[160]);
#endif
