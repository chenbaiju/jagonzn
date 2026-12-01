/*
 * 文件职责：L3A 自主启动会话编排层接口头文件。
 * 所属层级：L3A 自主启动会话胶水层，向上向板级主程序暴露简洁的 init/poll 接口，
 *           向下整合自主启动协调器（tl_bootstrap）、CH395 Socket1 授时状态机（tl_time_ch395）、
 *           受保护长效配置源（tl_boot_config_source）、演进熵存储（tl_entropy_storage）与客户端装填器（tl_boot_client）。
 * 依赖说明：依赖 jagonzn_bootstrap.h、jagonzn_boot_config.h、jagonzn_boot_client.h、
 *           jagonzn_entropy_state.h 与 jagonzn_time_ch395.h。
 */
#ifndef TL_STARTUP_SESSION_H
#define TL_STARTUP_SESSION_H
#include "jagonzn_bootstrap.h"
#include "jagonzn_boot_config.h"
#include "jagonzn_boot_client.h"
#include "jagonzn_entropy_state.h"
#include "jagonzn_time_ch395.h"

/*
 * 结构体：tl_startup_application
 * 用途：板级主程序向启动会话提供的应用层回调表，所有函数指针均须非空。
 * 字段说明：
 *   - context        ：透传给本结构体所有回调的不透明上下文指针。
 *   - collect        ：每轮轮询入口调用，用于在启动等待期间持续采集锁控串口帧与发送网络心跳。
 *   - network_ready  ：查询 DHCP/网络是否就绪；返回 1 就绪、0 等待、-1 驱动故障。
 *   - socket0_closed ：Socket0/Socket1 互斥查询；仅返回 1 时允许 Socket1 打开并独占 CH395 片内缓冲。
 *   - current_tick   ：必须读取当前单调计时；不能返回本轮poll缓存值（用于授时验签与取熵后精确补计耗时）。
 *   - credential     ：受保护凭据槽查找回调。
 *   - publish        ：模型/特性及UTC锚点核对后发布；prepared->ready仍为0，不能跳过该步骤；
 *                      返回 0 表示确认发布，非 0 时会话会立即擦除 prepared 并转入退避。
 */
typedef struct {
 void *context;void (*collect)(void *);int (*network_ready)(void *);int (*socket0_closed)(void *);
 /* 必须读取当前单调计时；不能返回本轮poll缓存值。 */
 uint32_t (*current_tick)(void *);
 tl_credential_lookup credential;
 /* 模型/特性及UTC锚点核对后发布；prepared->ready仍为0，不能跳过该步骤。 */
 int (*publish)(void *,const tl_long_config *,tl_test_config *,uint32_t anchor_tick);
} tl_startup_application;

/*
 * 结构体：tl_startup_session
 * 用途：单次自主启动会话的完整运行状态（通常与 tl_seed_store 一起暂存于未初始化的 TLS 共享工作区）。
 * 字段说明：
 *   - boot        ：自主启动协调状态机实例（驱动配置加载、授时挑战、验签与交接）。
 *   - time        ：CH395 Socket1 签名授时非阻塞传输状态机实例。
 *   - config      ：受保护长效配置加载源指针。
 *   - entropy     ：持久化演进熵存储接口指针（单次成功启动会连续演进两次：授时 nonce 与 TLS 初始熵）。
 *   - application ：值拷贝保存的板级应用回调表。
 *   - prepared    ：指向主程序目标 tl_test_config 缓冲区（位于共享工作区之外，准备完毕后交由 publish 发布）。
 *   - ticks       ：缓存当前一次 tl_startup_poll 传入的轮询时刻，供内部 exchange 回调透传给 Socket1 超时计算。
 */
typedef struct {
 tl_bootstrap boot;tl_time_ch395 time;
 tl_boot_config_source *config;const tl_entropy_storage *entropy;
 tl_startup_application application;tl_test_config *prepared;uint32_t ticks;
} tl_startup_session;

/*
 * 功能：校验全部必备依赖指针与回调函数，清零会话状态与目标输出缓冲 out，并初始化内部 tl_bootstrap 状态机。
 * 参数：
 *   1. 第 1 参数（tl_startup_session *）：待初始化的启动会话实例指针，不可为 NULL。
 *   2. 第 2 参数（tl_boot_config_source *）：受保护长效配置加载源指针，不可为 NULL。
 *   3. 第 3 参数（const tl_entropy_storage *）：持久化演进熵存储接口指针，不可为 NULL。
 *   4. 第 4 参数（const tl_startup_application *）：板级应用回调表指针，自身及所有函数指针均不可为 NULL。
 *   5. 第 5 参数（tl_test_config *）：输出客户端配置结构指针，初始化时会立即擦除清零以防旧配置残留。
 *   6. 第 6 参数（uint64_t minimum_utc）：签名授时允许接受的最小可信 UTC 毫秒底限（2024~2099 年）。
 * 返回值：0 表示初始化成功；-1 表示任一参数或回调为空，或 minimum_utc 越界。
 * 调用前置：在进入自主启动等待循环前调用一次；out 必须位于独立于 TLS 共享工作区的内存区域。
 */
int tl_startup_init(tl_startup_session *,tl_boot_config_source *,const tl_entropy_storage *,
                    const tl_startup_application *,tl_test_config *,uint64_t minimum_utc);

/*
 * 功能：非阻塞推进一次自主启动会话；在完成交接（phase=4）或出错转退避（phase=5）时自动关闭 CH395 Socket1。
 * 参数：
 *   1. 第 1 参数（tl_startup_session *）：已初始化的启动会话实例指针，不可为 NULL。
 *   2. 第 2 参数（uint32_t ticks）：当前单调毫秒时间戳。
 * 返回值：1 表示已完成配置装填与发布交接；0 表示仍在等待或退避中；-1 表示参数为空或本轮失败进入退避。
 * 调用前置：须先调用 tl_startup_init；一旦客户端初始化并接管共享工作区后，禁止再调用本函数。
 */
int tl_startup_poll(tl_startup_session *,uint32_t ticks);
#endif
