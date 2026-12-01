/*
 * 文件职责：L3A 板级自主启动材料供应接口头文件（TL_AUTONOMOUS_BOOT 编译模式专用）。
 * 所属层级：L3A 启动适配与硬件安全供应边界层，衔接主程序（jagonzn_board_main.c）
 *           与片内受保护供应实现（如 jagonzn_board_protected_boot.c）。
 * 依赖说明：依赖自主启动会话（jagonzn_startup_session.h）、早期锁控记录导入
 *           （jagonzn_early_import.h）以及锁控运行时特性定义（jagonzn_lock_runtime.h）。
 * 移植边界与安全红线：
 *   - 必须由真实板级受保护供应实现提供，严禁以测试密钥、固定种子或 PC RAM 配置替代。
 *   - 不得在此接口中自动开启芯片保护字节（RDP/sLib）或自动擦除未审查的 Flash 分区。
 */
#ifndef TL_BOARD_BOOT_H
#define TL_BOARD_BOOT_H
#include "jagonzn_startup_session.h"
#include "jagonzn_early_import.h"
#include "jagonzn_lock_runtime.h"
/*
 * 结构体：tl_board_boot_inputs
 * 用途：承载板级受保护供应层向主程序交付的全部自主启动输入句柄与静态特性参数。
 * 生命周期与内存约束：
 *   由真实板级供应实现提供；禁止使用测试密钥/固定种子/PC RAM配置替代。
 *   session仅在客户端初始化前存活；early须覆盖后续导入。启动工作区可与尚未初始化的TLS状态分时共享，交接后不再访问。
 *   early必须已在独占分区打开，身份域须匹配设备密钥摘要及认证模型。
 *   不在这里自动开启保护字节或擦除未审查分区。
 * 字段说明：
 *   - session            ：自主启动会话工作区指针（通常借用 tl_client_startup_workspace，与 TLS 状态分时复用，tl_client_init 后必须置空失效）。
 *   - early              ：已打开的早期锁控记录存储句柄（独占 Flash 分区，用于承接客户端就绪前捕获的锁控帧并在上线后逐条导入 outbox）。
 *   - config             ：受保护长效配置加载源句柄（绑定只读 Flash 端口与密钥供应回调，交接后不再访问）。
 *   - entropy            ：持久化演进熵存储接口（基于单调半字计数器与认证加密种子页，交接后不再访问）。
 *   - credential         ：受保护凭据查找回调（按 credential_ref 查回设备 token 等凭据记录）。
 *   - credential_context ：透传给 credential 回调的不透明上下文指针（通常持有已验证设备身份）。
 *   - features           ：板级核定的锁控运行时特性（ready、owned_pages、物模型版本、UTC 偏移、时钟不确定度及协议能力位图）。
 *   - minimum_utc        ：签名授时允许接受的最小可信 UTC 毫秒时间戳底限（防时间回滚攻击）。
 */
typedef struct {
 tl_startup_session *session;tl_early_store *early;
 tl_boot_config_source *config;const tl_entropy_storage *entropy;
 tl_credential_lookup credential;void *credential_context;
 tl_runtime_features features;uint64_t minimum_utc;
} tl_board_boot_inputs;

/*
 * 功能：校验芯片硬件保护状态与片内受保护供应材料，初始化各独立 Flash 端口与共享启动工作区，
 *       并装配自主启动所需的全部句柄与运行时特性到输出结构体。
 * 参数：
 *   1. 第 1 参数（tl_board_boot_inputs *）：输出结构体指针，函数入口会清零，成功时填满有效句柄与特性；不可为 NULL。
 * 返回值：0 表示全部保护校验与材料装配通过；非 0（-1）表示任一硬件保护、sLib 材料、
 *         长效配置、演进种子或早期存储分区校验失败（调用方应进入退避重试，不得静默降级）。
 * 调用前置：
 *   - 仅在 tl_client_init 尚未调用（TLS 共享工作区尚未被在线态占用）前调用。
 *   - 未提供真实供应实现时，TL_AUTONOMOUS_BOOT候选必须链接失败，不能静默降级。
 */
int tl_board_boot_materials(tl_board_boot_inputs *);
#endif
