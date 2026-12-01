#ifndef TIME_CH395_MOCK_H
#define TIME_CH395_MOCK_H
#include <stdint.h>
typedef unsigned short UINT16;
#define PHY_DISCONN 0
#define PROTO_TYPE_TCP 3
#define SINT_STAT_CONNECT 8
#define SINT_STAT_DISCONNECT 16
#define SINT_STAT_TIM_OUT 64
void tl_port_watchdog(void);unsigned tl_port_network_fault(void);
unsigned CH395CMDGetPHYStatus(void);void CH395CloseSocket(unsigned);unsigned CH395GetSocketInt(unsigned);
void CH395SetSocketDesIP(unsigned,unsigned char *);void CH395SetSocketDesPort(unsigned,unsigned);
void CH395SetSocketSourPort(unsigned,unsigned);void CH395SetSocketProtType(unsigned,unsigned);
void CH395SetSocketRecvBuf(unsigned,unsigned,unsigned);void CH395SetSocketSendBuf(unsigned,unsigned,unsigned);
unsigned CH395OpenSocket(unsigned);unsigned CH395TCPConnect(unsigned);
void CH395SendData(unsigned,unsigned char *,UINT16);unsigned CH395GetRecvLength(unsigned);
void CH395GetRecvData(unsigned,UINT16,unsigned char *);
#endif
