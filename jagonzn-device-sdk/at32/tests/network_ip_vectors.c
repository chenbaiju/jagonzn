/* 替换厂商读接口，执行正式恢复逻辑；不访问真实串口或网络。 */
#define JAGONZN_BOARD_PORT_H
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* 固定参考厂商CH395INC.H：断开=1，四种已协商连接模式为2/4/8/16。 */
#define PHY_DISCONN 1
#define PHY_10M_FLL 2
#define PHY_10M_HALF 4
#define PHY_100M_FLL 8
#define PHY_100M_HALF 16
static unsigned phy = PHY_DISCONN, dhcp, fault, phy_reads, dhcp_reads, ip_reads;
static unsigned char lease[20];
static unsigned char CH395CMDGetPHYStatus(void) { ++phy_reads; return (unsigned char)phy; }
static unsigned char CH395GetDHCPStatus(void) { ++dhcp_reads; return (unsigned char)dhcp; }
static void CH395GetIPInf(unsigned char *out) { ++ip_reads; memcpy(out, lease, sizeof(lease)); }
static unsigned tl_port_network_fault(void) { return fault; }
#include "jagonzn_network_ip.h"

int main(void)
{
    unsigned char out[4] = {9, 8, 7, 6};
    const unsigned char unchanged[4] = {9, 8, 7, 6};
    uint32_t last = 0;
    unsigned i;
    /* 断线及DHCP失败不会伪造成功，也不会读不必要的IP字段。 */
    assert(!tl_network_read_ip(out) && phy_reads == 1 && dhcp_reads == 0 && ip_reads == 0);
    phy = 2; dhcp = 1;
    assert(!tl_network_read_ip(out) && dhcp_reads == 1 && ip_reads == 0);
    dhcp = 0; memcpy(lease, "\300\250\001\213", 4); fault = 1;
    assert(!tl_network_read_ip(out) && !memcmp(out, unchanged, 4));
    fault = 0;
    /* 未知PHY字节（含0及多个模式位同时置位）不能恢复可联网标记。 */
    for (i = 0; i < 256; ++i) {
        phy = i; memcpy(out, unchanged, 4);
        if (i == 2 || i == 4 || i == 8 || i == 16) assert(tl_network_read_ip(out) && !memcmp(out, lease, 4));
        else assert(!tl_network_read_ip(out) && !memcmp(out, unchanged, 4));
    }
    phy = PHY_100M_FLL;
    for (i = 0; i < 256; ++i) {
        lease[0] = (unsigned char)i;
        memcpy(out, unchanged, 4);
        if (!i || i == 127 || i >= 224) assert(!tl_network_read_ip(out) && !memcmp(out, unchanged, 4));
        else assert(tl_network_read_ip(out) && !memcmp(out, lease, 4));
    }
    /* 先取得租约、后拔线清本地标记；重插没有新DHCP中断，仍能按时恢复原租约。 */
    memcpy(lease, "\300\250\001\213", 4); phy = PHY_DISCONN;
    assert(!tl_network_ip_due(999, &last, 0) && last == 0);
    assert(tl_network_ip_due(1000, &last, 0) && !tl_network_read_ip(out));
    phy = 4;
    assert(!tl_network_ip_due(1999, &last, 0));
    assert(tl_network_ip_due(2000, &last, 0) && tl_network_read_ip(out) && !memcmp(out, lease, 4));
    assert(!tl_network_ip_due(9000, &last, 1) && last == 2000);
    /* 新地址与临时失败后成功同样可读回；限频跨32位回绕不提前、不饥饿。 */
    lease[3] = 140; dhcp = 1;
    assert(tl_network_ip_due(9000, &last, 0) && !tl_network_read_ip(out));
    dhcp = 0;
    assert(tl_network_ip_due(10000, &last, 0) && tl_network_read_ip(out) && out[3] == 140);
    last = UINT32_MAX - 499;
    assert(!tl_network_ip_due(499, &last, 0));
    assert(tl_network_ip_due(500, &last, 0) && last == 500);
    puts("physical link / retained DHCP lease / missed interrupt / invalid address / read fault / tick wrap PASS");
    return 0;
}
