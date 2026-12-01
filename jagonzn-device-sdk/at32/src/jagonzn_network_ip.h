/*
 * ============================================================================
 * 文件名称: jagonzn_network_ip.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   提供 CH395 以太网芯片 DHCP 获址阶段的限频轮询判定与可信 IPv4 地址
 *   原子读回辅助函数，防止 PHY 未就绪、串口故障或异常网段地址污染运行态。
 * 外部依赖:
 *   - jagonzn_board_port.h (声明 CH395 驱动命令、PHY 标志位及
 *     tl_port_network_fault() 底层通信故障查询接口)
 * 可移植性与约束:
 *   - tl_network_ip_due() 纯时间逻辑，与硬件无关；
 *   - tl_network_read_ip() 依赖 CH395 命令接口，移植到其他以太网/模组芯片时
 *     需对应替换 PHY 链路检查、DHCP 状态查询与 IP 读取调用。
 * ============================================================================
 */
#ifndef JAGONZN_NETWORK_IP_H
#define JAGONZN_NETWORK_IP_H
#include "jagonzn_board_port.h"

/*
 * 功能说明:
 *   判断当前是否到达再次轮询 DHCP IP 地址的周期。
 *   DHCP 租约未改变时不能依赖芯片再次触发新的完成中断，因此在尚未获得 IP
 *   期间按 1000ms 间隔限频读回；采用无符号差值确保 32 位 tick 回绕时仍准确限频。
 * 参数说明(按声明顺序):
 *   1. now    (uint32_t)  : 当前单调毫秒滴答值(如 tl_millis)。
 *   2. last   (uint32_t *): 指向“上次执行 IP 读回的时间戳”变量指针；
 *                           当函数返回 1 时会被就地更新为 now。调用方须保证非 NULL。
 *   3. has_ip (unsigned)  : 当前是否已持有有效 IP(非 0 表示已有 IP，0 表示尚未获址)。
 * 返回值:
 *   - 1 : 尚未持有 IP 且距上次轮询已满 1000ms，调用方可执行一次 IP 读回；
 *   - 0 : 已有 IP 或尚未到 1000ms 轮询周期，本次不读回。
 */
static int tl_network_ip_due(uint32_t now, uint32_t *last, unsigned has_ip)
{
    if (has_ip || (uint32_t)(now - *last) < 1000) return 0;
    *last = now; return 1;
}

/*
 * 功能说明:
 *   校验 CH395 物理链路(PHY)、DHCP 状态与底层通信健康后读取本机 IPv4 地址。
 *   只有 PHY、DHCP 及完整读回全部可信且地址属于合法单播段时才更新输出数组，
 *   任意检查失败均不写入 out，避免留下半截或伪造地址。
 * 参数说明(按声明顺序):
 *   1. out (volatile unsigned char [4]): 输出 4 字节 IPv4 地址缓冲区
 *                                        (如全局诊断数组 tl_board_ip)，仅在返回 1 时更新。
 * 返回值:
 *   - 1 : PHY 单一合法速率已联通、DHCP 成功、串口无故障且 IPv4 合法，已写入 out；
 *   - 0 : 链路未通、PHY 状态位异常(多位置位)、DHCP 未完成、通信故障或 IP 非法，
 *         out 保持原值不变。
 * 校验细节说明:
 *   - (phy & (phy - 1)) 用于检测 phy 是否出现多个速率位同时置位的总线乱码；
 *   - CH395GetDHCPStatus() 返回 0 表示 DHCP 获址成功，非 0 表示未完成或失败；
 *   - 拒绝 0.x.x.x(未指定)、127.x.x.x(环回)及 >= 224.x.x.x(组播/保留地址)。
 */
static int tl_network_read_ip(volatile unsigned char out[4])
{
    unsigned char ip[20];
    unsigned i, phy = CH395CMDGetPHYStatus();
    /* 必须恰好命中 10M/100M 半/全双工之一(单比特置位)，且 DHCP 状态为 0(成功) */
    if (!(phy & (PHY_10M_FLL | PHY_10M_HALF | PHY_100M_FLL | PHY_100M_HALF)) ||
        (phy & (phy - 1)) || CH395GetDHCPStatus()) return 0;
    CH395GetIPInf(ip);
    /* 核验 CH395 串口无通信异常，并过滤 0/127/224+ 非法单播首字节 */
    if (tl_port_network_fault() || !ip[0] || ip[0] == 127 || ip[0] >= 224) return 0;
    for (i = 0; i < 4; ++i) out[i] = ip[i];
    return 1;
}
#endif
