/*
 * 文件职责：L3A 自主启动客户端配置装填接口头文件。
 * 所属层级：L3A 启动材料汇合与客户端交接层，负责将认证长效配置、受保护凭据 token、
 *           新鲜随机熵与可信授时锚点校验并封装为 v2 格式的 tl_test_config。
 * 依赖说明：依赖客户端置备结构定义（jagonzn_client.h）与长效配置结构定义（jagonzn_long_config.h）。
 * 安全与时序边界：
 *   - 本接口不直接修改主程序全局 RAM 配置，且输出结构的 ready 字段始终保持 0；
 *   - 必须由板级发布器进一步核对物模型/特性后，再显式置位 TL_TEST_CONFIG_READY；
 *   - 后续调用 tl_client_init 时必须沿用本次传入的同一 now_tick 作为单调时间锚点。
 */
#ifndef TL_BOOT_CLIENT_H
#define TL_BOOT_CLIENT_H
#include "jagonzn_client.h"
#include "jagonzn_long_config.h"

/*
 * 功能：校验全部启动材料与授时新鲜度，补计验签与凭据解析耗时（now_tick - at_tick），
 *       将完整 v2 客户端配置原子写入输出结构 out（ready 保持 0）。
 * 输入必须来自认证配置/受保护凭据/可信授时/新鲜随机源。
 * 补计验签和凭据解析耗时，过旧锚点拒绝。输出ready始终为0；
 * 后续tl_client_init须使用同一now_tick锚点，不能换成较晚ticks而丢失耗时。
 * 板级启动核定模型/特性后才能最后发布ready，不写现有RAM全局变量。
 * 参数：
 *   1. 第 1 参数（const tl_long_config *）：已认证解封的长效配置指针，不得与 out 重叠。
 *   2. 第 2 参数（const char [65]）：64 位十六进制 ASCII + 末尾 '\0' 的受保护设备认证 token，不得与 out 重叠。
 *   3. 第 3 参数（const unsigned char [32]）：本次启动新演进的 32 字节非全零 DRBG 初始熵，不得与 out 重叠。
 *   4. 第 4 参数（uint64_t utc_at_tick）：对应 at_tick 时刻的可信 UTC 毫秒时间戳（范围 2024-01-01..2099-12-31）。
 *   5. 第 5 参数（uint32_t at_tick）：授时验签完成时绑定的单调毫秒 tick。
 *   6. 第 6 参数（uint32_t now_tick）：调用本函数前即时读取的当前单调毫秒 tick，用于补计耗时 age = now_tick - at_tick。
 *   7. 第 7 参数（uint32_t uncertainty_ms）：授时协议估算的不确定度（毫秒），须满足 uncertainty_ms < 1000 且 age < 1000 - uncertainty_ms。
 *   8. 第 8 参数（tl_test_config *）：输出客户端配置结构指针；仅校验全部通过后更新，失败时不修改其内容。
 * 返回值：0 表示校验通过并已装填 v2 配置（out->ready == 0）；-1 表示任一参数空/内存重叠/时间超限/token 格式非法/全零熵/公钥配置非法。
 * 调用前置：由启动会话在授时验签与凭据解析后调用；out 不得与任何输入缓冲区内存重叠。
 */
int tl_boot_client_prepare(const tl_long_config *,const char token[65],const unsigned char entropy[32],
                           uint64_t utc_at_tick,uint32_t at_tick,uint32_t now_tick,
                           uint32_t uncertainty_ms,tl_test_config *);
#endif
