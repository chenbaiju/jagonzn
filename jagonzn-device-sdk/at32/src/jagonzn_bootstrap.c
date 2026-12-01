/*
 * 文件实现概述：L3A 自主启动协调状态机核心实现（jagonzn_bootstrap.h）。
 * 状态机设计要点：
 *   1. 非阻塞轮询驱动：每次 tl_boot_poll 必先执行 p->collect，确保等待网络或授时期间不遗漏锁控串口事件；
 *   2. 严格时效约束：单次签名授时挑战有效期 900ms（超时即作废并转入退避），失败后统一退避 3000ms 再重头开始；
 *   3. 最小秘密暴露期：授时随机 nonce 与解析出的 64B 设备 token 均仅存于局部栈缓冲，使用后立即通过 volatile clear() 擦除。
 */
#include "jagonzn_bootstrap.h"
#include <string.h>

/* 使用 volatile 指针逐字节清零栈上临时 nonce 与 token，防止编译器优化删除擦除操作。 */
static void clear(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}

/*
 * 功能：校验最小可信 UTC 底限位于 [2024-01-01T00:00:00Z, 2099-12-31T23:59:59.999Z]，清零状态机并设定底限。
 */
int tl_boot_init(tl_bootstrap *s,uint64_t floor){
 if(!s||floor<1704067200000ULL||floor>4102444799999ULL)return -1;
 memset(s,0,sizeof(*s));s->minimum_utc=floor;return 0;
}

/* 统一错误转退避辅助：置 phase=5、记录退避起始 tick、失效当前授时挑战（防止旧挑战被重放接受）并返回 -1。 */
static int retry(tl_bootstrap *s,uint32_t tick){s->phase=5;s->retry_started=tick;s->challenge.active=0;return -1;}

/*
 * 功能：推进一次自主启动状态机。
 * 阶段迁移说明：
 *   - 入口先执行 p->collect() 持续采集业务事件；
 *   - phase == 4：已完成交接，直接返回 1；
 *   - phase == 5：退避等待，未满 3000ms 返回 0，满 3000ms 后复位为 phase = 0 并顺延执行；
 *   - phase == 0：调用 p->load 读取受保护长效配置并以 P-256 验证器校验合法性，通过则进 phase = 1；
 *   - phase == 1：检查 p->network 就绪后，拉取 32B 新鲜随机 nonce 构造 80B 授时挑战请求（随即擦除 nonce），进 phase = 2；
 *   - phase == 2：校验挑战耗时 <= 900ms -> 轮询 p->exchange 收取 160B 响应 -> tl_time_accept 验签并提取 utc/uncertainty ->
 *                 tl_config_resolve_credential 解析设备 token -> 回调 p->ready 交接并立即擦除 token -> 置 phase = 4 返回 1。
 */
int tl_boot_poll(tl_bootstrap *s,const tl_boot_ports *p,uint32_t tick){
 int r;unsigned char nonce[32];char token[65];uint64_t utc;uint32_t uncertainty;
 if(!s||!p||!p->collect||!p->load||!p->entropy||!p->network||!p->exchange||!p->credential||!p->ready)return -1;
 p->collect(p->context);
 /* 终态已交接：直接返回 1。 */
 if(s->phase==4)return 1;
 /* 失败退避态：等待满 3000ms 后回到 phase=0 重新开始。 */
 if(s->phase==5){if((uint32_t)(tick-s->retry_started)<3000)return 0;s->phase=0;}
 /* 阶段 0：加载并校验受保护长效配置与 P-256 公钥格式。 */
 if(s->phase==0){
  if(p->load(p->context,&s->config,s->identity)||tl_long_config_validate(&s->config,tl_config_p256_point))return retry(s,tick);
  s->phase=1;
 }
 /* 阶段 1：等待网络就绪，抽取新鲜 32B nonce 并构造 80B 授时挑战请求。 */
 if(s->phase==1){
  r=p->network(p->context);if(r<0)return retry(s,tick);if(!r)return 0;
  memset(nonce,0,sizeof(nonce));r=p->entropy(p->context,nonce);
  if(!r)r=tl_time_begin(&s->challenge,s->identity,nonce,tick,s->minimum_utc,s->request);
  clear(nonce,sizeof(nonce));if(r)return retry(s,tick);s->phase=2;
 }
 /* 阶段 2：在 900ms 窗口内等待签名授时响应，依次完成验签、凭据解析与启动交接。 */
 if(s->phase==2){
  if((uint32_t)(tick-s->challenge.started)>900)return retry(s,tick);
  r=p->exchange(p->context,s->request,s->response);if(r<0)return retry(s,tick);if(!r)return 0;
  if(tl_time_accept(&s->challenge,s->config.time_point,s->response,160,tick,&utc,&uncertainty))return retry(s,tick);
  if(tl_config_resolve_credential(&s->config,s->identity,p->credential,p->context,token))return retry(s,tick);
  r=p->ready(p->context,&s->config,token,utc,tick,uncertainty);clear(token,sizeof(token));
  if(r)return retry(s,tick);
  s->phase=4;return 1;
 }
 return 0;
}
