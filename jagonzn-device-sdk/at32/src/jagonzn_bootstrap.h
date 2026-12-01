/*
 * 文件职责：L3A 自主启动协调状态机接口头文件（与具体网络/Flash 硬件解耦的纯协议编排层）。
 * 所属层级：L3A 自主启动控制层，由 jagonzn_startup_session 驱动，向上衔接板级启动流程。
 * 依赖说明：依赖签名授时挑战协议（jagonzn_signed_time.h）与配置安全/凭据解析（jagonzn_config_security.h）。
 * 状态机流转概览（tl_bootstrap.phase）：
 *   - phase = 0：待加载并验证受保护长效配置（调用 load + P-256 公钥校验）；
 *   - phase = 1：等待网络就绪（DHCP 有效 IP），随后取新鲜 32B 熵并构造 80B 授时挑战请求；
 *   - phase = 2：非阻塞轮询授时交换（900ms 超时），验签 160B 响应、解析凭据 token 并回调 ready 交接；
 *   - phase = 4：启动材料已成功交接给 TLS/MQTT 客户端（仅代表交接完成，不代表 MQTT 已 online）；
 *   - phase = 5：失败退避态（3000ms 退避期满后自动重置回 phase = 0 重新发起启动周期）。
 */
#ifndef TL_BOOTSTRAP_H
#define TL_BOOTSTRAP_H
#include "jagonzn_signed_time.h"
#include "jagonzn_config_security.h"

/*
 * 结构体：tl_boot_ports
 * 用途：自主启动状态机的外部端口回调表，全部函数指针均须非空，否则 tl_boot_poll 返回 -1。
 * 字段说明：
 *   - context    ：透传给本结构体所有回调的不透明上下文指针。
 *   - collect    ：每轮轮询入口无条件优先调用，用于持续采集锁控串口事件与维护本地心跳，防止启动期丢事件。
 *   - load       ：加载并验证受保护封装与设备身份；返回 0 成功并输出 config 与 identity，非 0 失败。
 *   - entropy    ：生成本次授时防重放用的 32 字节密码学随机 nonce；返回 0 成功，非 0 失败。
 *   - network    ：查询底层网络是否具备发包条件（非阻塞）；1=就绪、0=等待、-1=故障转退避。
 *   - exchange   ：非阻塞执行 80B 授时请求发送与 160B 签名响应接收；1=收到完整响应、0=等待、-1=失败。
 *   - credential ：受保护凭据槽查找回调（按 credential_ref 查询设备认证 token）。
 *   - ready      ：授时验签与凭据解析成功后回调交接；必须将 utc 绑定到 ticks 并在 TLS 初始化前补计耗时，
 *                  token 仅在回调期间有效，返回后立即擦除；返回 0 确认交接，非 0 拒绝并转退避。
 */
typedef struct {
 void *context;
 void (*collect)(void *);
 /* load必须验证受保护封装与身份；0成功，非0失败。 */
 int (*load)(void *,tl_long_config *,unsigned char identity[32]);
 int (*entropy)(void *,unsigned char nonce[32]);
 /* network/exchange：1就绪、0等待、-1失败；交换必须非阻塞。 */
 int (*network)(void *);
 int (*exchange)(void *,const unsigned char request[80],unsigned char response[160]);
 tl_credential_lookup credential;
 /* ready必须将utc绑定到ticks，并在TLS前补计耗时；token仅在回调期间有效。 */
 int (*ready)(void *,const tl_long_config *,const char token[65],uint64_t utc,uint32_t ticks,uint32_t uncertainty);
} tl_boot_ports;

/*
 * 结构体：tl_bootstrap
 * 用途：自主启动状态机实例上下文，保存单次启动周期的中间配置、授时挑战与收发缓冲。
 * 字段说明：
 *   - config        ：已认证解封并通过校验的长效配置结构体。
 *   - challenge     ：当前活跃的签名授时挑战状态（含 identity、nonce、起点 tick 与最小 UTC 底限）。
 *   - identity      ：已认证的 32 字节设备身份摘要。
 *   - request       ：80 字节授时请求载荷（TLTQ 格式）。
 *   - response      ：160 字节签名授时响应载荷（TLTR 格式，含 64B P-256 签名）。
 *   - phase         ：当前状态机阶段（0=加载配置、1=等网建挑战、2=等授时与交接、4=已交接、5=失败退避）。
 *   - retry_started ：进入 phase=5 退避态时的单调毫秒时间戳（用于 3000ms 退避计时）。
 *   - minimum_utc   ：由 tl_boot_init 设定的最小可信 UTC 毫秒底限（防时间回滚）。
 */
typedef struct {
 tl_long_config config;tl_time_challenge challenge;unsigned char identity[32],request[80],response[160];
 uint32_t phase,retry_started;uint64_t minimum_utc;
} tl_bootstrap;

/* 每个启动周期清零初始化；phase=4只表示已交给TLS/MQTT，不代表online。 */

/*
 * 功能：清零并初始化自主启动状态机，设置防时间回滚的最小可信 UTC 毫秒底限。
 * 参数：
 *   1. 第 1 参数（tl_bootstrap *）：待初始化的状态机实例指针，不可为 NULL。
 *   2. 第 2 参数（uint64_t minimum_utc）：最小可信 UTC 毫秒时间戳，须位于 [1704067200000, 4102444799999]（2024~2099 年）。
 * 返回值：0 表示初始化成功（phase 归 0）；-1 表示指针为空或 minimum_utc 超出合法范围。
 * 调用前置：每次独立启动周期开始前调用一次。
 */
int tl_boot_init(tl_bootstrap *,uint64_t minimum_utc);

/*
 * 功能：按当前单调毫秒 tick 非阻塞推进一次自主启动状态机（先执行 collect，再按 phase 迁移）。
 * 参数：
 *   1. 第 1 参数（tl_bootstrap *）：已初始化的状态机实例指针，不可为 NULL。
 *   2. 第 2 参数（const tl_boot_ports *）：全部回调均已填充的端口表指针，不可为 NULL。
 *   3. 第 3 参数（uint32_t ticks）：当前单调毫秒时间戳（用于 900ms 授时超时与 3000ms 退避判断）。
 * 返回值：1 表示已交接完成（phase == 4）；0 表示仍在等待网络/授时响应或处于退避计时中；
 *         -1 表示参数非法或本轮发生错误（已自动进入 phase == 5 退避态）。
 * 调用前置：须先调用 tl_boot_init；建议由主循环按固定短周期（如 5ms）反复轮询直至返回 1。
 */
int tl_boot_poll(tl_bootstrap *,const tl_boot_ports *,uint32_t ticks);
#endif
