/*
 * 文件实现概述：L3A 自主启动会话编排实现（jagonzn_startup_session.h）。
 * 核心桥接职责：
 *   1. 将 tl_boot_ports 的 7 个抽象端口回调映射到板级应用回调、双页受保护配置源、
 *      演进熵存储以及 CH395 Socket1 授时状态机；
 *   2. 严格区分两次演进随机材料：第一次（entropy 回调）用于 80B 授时请求防重放 nonce，
 *      第二次（ready 回调）用于填充 TLS DRBG 初始熵，绝不复用同一份随机数；
 *   3. 在 ready 回调中调用实时 current_tick() 补计验签与取熵耗时后装填 tl_test_config，
 *      若板级 publish 拒绝则立即擦除 prepared 防止半成品凭据滞留 RAM；
 *   4. 在 tl_startup_poll 末尾检查 boot.phase：无论交接完成（4）还是失败退避（5），均立即调用
 *      tl_time_ch395_cancel 释放 Socket1，保证 MQTT 接管前 Socket1 处于彻底关闭状态。
 */
#include "jagonzn_startup_session.h"
#include <string.h>

/* 使用 volatile 指针擦除临时熵材料或被拒绝的 prepared 客户端配置，防止编译器优化消除。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}

/* 转发每轮采集回调到板级应用，保持锁控串口事件接收与网络心跳不断流。 */
static void collect(void *p){tl_startup_session *s=p;s->application.collect(s->application.context);}

/* 转发配置加载回调到受保护双页配置源 tl_boot_config_load。 */
static int load(void *p,tl_long_config *c,unsigned char id[32]){tl_startup_session *s=p;return tl_boot_config_load(s->config,c,id);}

/* 转发熵请求回调：推进持久化演进种子状态并输出 32B 授时防重放 nonce。 */
static int entropy(void *p,unsigned char nonce[32]){tl_startup_session *s=p;return tl_entropy_next(s->entropy,s->boot.identity,nonce);}

/* 转发网络就绪检查回调到板级应用。 */
static int network(void *p){tl_startup_session *s=p;return s->application.network_ready(s->application.context);}

/*
 * 功能：转发非阻塞授时交换请求至 CH395 Socket1 状态机。
 * 互斥保障：每次轮询先查询板级 socket0_closed()==1，确保 Socket0 未打开才允许 Socket1 操作 CH395 缓冲。
 */
static int exchange(void *p,const unsigned char request[80],unsigned char response[160]){
 tl_startup_session *s=p;unsigned closed=s->application.socket0_closed(s->application.context)==1;
 return tl_time_ch395_poll(&s->time,&s->boot.config,request,s->ticks,closed,response);
}

/* 转发受保护凭据查找回调到板级应用。 */
static int credential(void *p,const char *ref,tl_credential_record *out){tl_startup_session *s=p;return s->application.credential(s->application.context,ref,out);}

/*
 * 功能：授时验签与凭据解析成功后的交接回调。
 * 执行顺序：
 *   1. 调用 tl_entropy_next 再演进一次独立 32B 熵材料作为 TLS DRBG 种子；
 *   2. 调用实时 current_tick() 获取此刻精确单调时间 now（补计验签、凭据查询与二次取熵的真实耗时）；
 *   3. 调用 tl_boot_client_prepare 装填 v2 版 prepared 配置并立刻擦除栈上临时熵；
 *   4. 调用板级 publish 核对模型/特性并发布 ready；若 publish 返回失败，则立即擦除 prepared 全部内容。
 */
static int ready(void *p,const tl_long_config *c,const char token[65],uint64_t utc,uint32_t tick,uint32_t uncertainty){
 tl_startup_session *s=p;unsigned char material[32];int r;uint32_t now;
 memset(material,0,32);r=tl_entropy_next(s->entropy,s->boot.identity,material);
 now=s->application.current_tick(s->application.context);
 if(!r)r=tl_boot_client_prepare(c,token,material,utc,tick,now,uncertainty,s->prepared);
 wipe(material,32);if(r)return -1;
 r=s->application.publish(s->application.context,c,s->prepared,now);
 if(r)wipe(s->prepared,sizeof(*s->prepared));
 return r;
}

/*
 * 功能：初始化自主启动会话，绑定各模块指针、擦除输出缓冲 out 并以底限时间 floor 初始化 tl_bootstrap。
 */
int tl_startup_init(tl_startup_session *s,tl_boot_config_source *config,const tl_entropy_storage *state,const tl_startup_application *app,tl_test_config *out,uint64_t floor){
 if(!s||!config||!state||!app||!out||!app->collect||!app->network_ready||!app->socket0_closed||!app->current_tick||!app->credential||!app->publish)return -1;
 memset(s,0,sizeof(*s));s->config=config;s->entropy=state;s->application=*app;s->prepared=out;wipe(out,sizeof(*out));return tl_boot_init(&s->boot,floor);
}

/*
 * 功能：组装临时 tl_boot_ports 回调表并驱动一次 tl_boot_poll；
 *       若本轮结束后状态进入交接终态（4）或失败退避态（5），立即取消并关闭 CH395 Socket1。
 */
int tl_startup_poll(tl_startup_session *s,uint32_t tick){
 tl_boot_ports ports;int r;if(!s)return -1;
 memset(&ports,0,sizeof(ports));ports.context=s;ports.collect=collect;ports.load=load;ports.entropy=entropy;ports.network=network;ports.exchange=exchange;ports.credential=credential;ports.ready=ready;
 s->ticks=tick;r=tl_boot_poll(&s->boot,&ports,tick);
 if(s->boot.phase==5||s->boot.phase==4)tl_time_ch395_cancel(&s->time);
 return r;
}
