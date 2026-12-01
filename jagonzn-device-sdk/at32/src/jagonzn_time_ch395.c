/*
 * 文件实现概述：L3A 基于 CH395 Socket1 的启动签名授时收发状态机实现（jagonzn_time_ch395.h）。
 * 编译目标切换：
 *   - 默认板级编译：引入 jagonzn_board_port.h 直接调用真实 CH395 驱动与喂狗接口；
 *   - 定义 TL_TIME_CH395_HOST：引入 time_ch395_mock.h 供宿主单元测试离线验证全部状态迁移与边界错误。
 * 状态机流转（tl_time_ch395.phase）：
 *   - phase = 0（空闲）：检查 PHY/串口无故障 -> 编码 HTTP POST 请求 -> 关闭并清残余中断 -> 配置 Socket1
 *     （目标 IP/time_port、动态源端口 49152..65535、TCP、接收块 0 占 8 块、发送块 8 占 8 块）-> 发起 TCP 连接 -> 进入 phase = 1；
 *   - phase = 1（等待建链）：读取 Socket1 中断，超时/断开立即终止；收到 SINT_STAT_CONNECT 后发送 HTTP 请求 -> 进入 phase = 2；
 *   - phase = 2（等待响应）：持续读取 Socket1 接收数据追加至 512B 响应缓冲并交给 tl_time_http_response 解析；
 *     解析返回 1 时拷贝 160B 签名正文并关闭 Socket1 返回 1；解析报错、缓冲溢出或对端提前断链均关闭 Socket1 返回 -1。
 */
#include "jagonzn_time_ch395.h"
#include "jagonzn_time_http.h"
#include <string.h>
#ifndef TL_TIME_CH395_HOST
#include "jagonzn_board_port.h"
#else
#include "time_ch395_mock.h"
#endif

/* 统一收尾辅助：关闭 CH395 Socket1、将状态机复位回空闲态 phase=0，并透传返回值 result。 */
static int stop(tl_time_ch395 *s,int result){CH395CloseSocket(1);s->phase=0;return result;}

/* 清零初始化状态机内存（不操作 CH395 硬件）。 */
void tl_time_ch395_init(tl_time_ch395 *s){if(s)memset(s,0,sizeof(*s));}

/* 若状态机处于活跃态（phase!=0），主动关闭 Socket1 并复位为空闲态。 */
void tl_time_ch395_cancel(tl_time_ch395 *s){if(s&&s->phase)(void)stop(s,-1);}

/*
 * 功能：非阻塞推进 CH395 Socket1 HTTP 授时收发状态机。
 * 关键保护：
 *   - 严格校验 idle(socket0_closed) 非 0，确保 Socket0 未打开时才访问共享片内缓冲；
 *   - 每轮进入即喂狗；活跃会话超过 900ms 或上层传入的 80B challenge 变化立即中止；
 *   - 全流程任何 CH395 串口粘滞故障或 PHY 断开均立刻通过 stop() 释放 Socket1 并返回 -1。
 */
int tl_time_ch395_poll(tl_time_ch395 *s,const tl_long_config *c,const unsigned char challenge[80],uint32_t now,unsigned idle,unsigned char out[160]){
 unsigned status,count,result;const unsigned char *body;int parsed;
 if(!s||!c||!challenge||!out)return -1;
 /* 互斥检查：若 Socket0 未关闭则拒绝访问 CH395 共享缓冲，若 Socket1 已开则立刻收口关闭。 */
 if(!idle){if(s->phase)return stop(s,-1);return -1;}
 tl_port_watchdog();
 /* 活跃会话守卫：超时（>900ms）或挑战内容变更均作废当前连接。 */
 if(s->phase&&((uint32_t)(now-s->started)>900||memcmp(challenge,s->challenge,80)))return stop(s,-1);
 /* 阶段 0：编码 HTTP 授时请求，配置 Socket1 缓冲（收块 0 占 8 块、发块 8 占 8 块）并发起 TCP 连接。 */
 if(!s->phase){
  if(tl_port_network_fault()||CH395CMDGetPHYStatus()==PHY_DISCONN)return -1;
  if(tl_time_http_request(c,challenge,s->request,sizeof(s->request),&s->request_size))return -1;
  memcpy(s->challenge,challenge,80);s->response_size=0;s->started=now;
  CH395CloseSocket(1);(void)CH395GetSocketInt(1);
  CH395SetSocketDesIP(1,(unsigned char *)c->ip);CH395SetSocketDesPort(1,c->time_port);
  CH395SetSocketSourPort(1,49152u+(++s->source_sequence&16383u));CH395SetSocketProtType(1,PROTO_TYPE_TCP);
  CH395SetSocketRecvBuf(1,0,8);CH395SetSocketSendBuf(1,8,8);
  result=CH395OpenSocket(1);if(!result)result=CH395TCPConnect(1);
  if(result||tl_port_network_fault())return stop(s,-1);
  s->phase=1;return 0;
 }
 /* 活跃期监控：检查通信/PHY 故障并读取 Socket1 专属中断位，TCP 超时立即失败。 */
 if(tl_port_network_fault()||CH395CMDGetPHYStatus()==PHY_DISCONN)return stop(s,-1);
 status=CH395GetSocketInt(1);
 if(status&SINT_STAT_TIM_OUT)return stop(s,-1);
 /* 阶段 1：等待 TCP 建链完成；一旦收到 SINT_STAT_CONNECT 立即发送整包 HTTP 请求并切至阶段 2。 */
 if(s->phase==1){
  if(status&SINT_STAT_DISCONNECT)return stop(s,-1);
  if(!(status&SINT_STAT_CONNECT))return 0;
  CH395SendData(1,s->request,(UINT16)s->request_size);if(tl_port_network_fault())return stop(s,-1);
  s->phase=2;
 }
 /* 阶段 2：读取 Socket1 接收数据（先读数据再检查 DISCONNECT，避免丢失带 FIN 一起到达的最后字节）并流式解析 HTTP。 */
 count=CH395GetRecvLength(1);
 if(tl_port_network_fault()||count>sizeof(s->response)-s->response_size)return stop(s,-1);
 if(count){
  CH395GetRecvData(1,(UINT16)count,s->response+s->response_size);if(tl_port_network_fault())return stop(s,-1);s->response_size+=count;
  parsed=tl_time_http_response(s->response,s->response_size,&body);
  if(parsed<0)return stop(s,-1);
  if(parsed==1){memcpy(out,body,160);return stop(s,1);}
 }
 /* 若已收到对端断开且尚未拼出完整 160B 响应，则本次授时失败并关闭 Socket1。 */
 if(status&SINT_STAT_DISCONNECT)return stop(s,-1);
 return 0;
}
