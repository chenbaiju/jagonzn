/*
 * 文件职责：Jagonzn L3B 早期未联网来源导入层 —— 早期身份域绑定与向主队列隔离区幂等转交接口。
 *
 * 所属层次与前置依赖：
 * - 位于 L3B 早期来源缓冲（jagonzn_early_store）与主耐久发件箱（jagonzn_lock_outbox）之间，
 *   负责在设备完成认证启动、联网并获得可信 UTC 时间后，将启动前捕获的早期事件安全导入主队列隔离区。
 * - 依赖 BearSSL SHA-256 计算域分离身份摘要及确定性 RFC 9562 UUIDv7 标识，不导出任何原始设备密钥。
 *
 * 安全与幂等约束：
 * - 身份域严格绑定“设备密钥摘要 + 当前物模型版本”，阻止不同设备、项目或物模型版本间误导入旧来源；
 * - 导入时冻结的 trusted_now_ms 仅用作确定性 UUIDv7 的 48 位排序时间戳前缀，绝不修改事件原始发生 UTC。
 */
#ifndef TL_EARLY_IMPORT_H
#define TL_EARLY_IMPORT_H
#include "jagonzn_early_store.h"
#include "jagonzn_lock_outbox.h"
/* 域绑定设备密钥摘要和当前模型；不导出密钥。 */
/*
 * 功能：按设备密钥派生摘要与物模型版本号，计算 32 字节早期来源专属身份域摘要。
 * 参数：
 *   [1] 32 字节设备密钥相关身份摘要（不可为 NULL，不得全零）。
 *   [2] 物模型版本号字符串（不可为 NULL，须通过 tl_mqtt_model_version_valid 校验）。
 *   [3] 输出 32 字节身份域摘要缓冲区（不可为 NULL）。
 * 返回值：
 *   0  - 计算成功，结果写入 out（SHA256("TL-EARLY-DOMAIN-v1" || digest || model)）；
 *   -1 - 参数为空、digest 全零或物模型版本格式非法。
 * 安全约束：
 *   使用固定域分离前缀 "TL-EARLY-DOMAIN-v1"，避免与配置身份或发件箱身份摘要发生哈希域碰撞。
 */
int tl_early_domain_parts(const unsigned char digest[32],const char *model,unsigned char out[32]);
/*
 * 功能：从已就绪的主发件箱 tl_lock_outbox 中提取设备身份摘要与物模型版本，计算其期望早期身份域。
 * 参数：
 *   [1] 已打开并完成身份及模型绑定的主发件箱指针（不可为 NULL 且须 ready != 0）。
 *   [2] 输出 32 字节身份域摘要缓冲区（不可为 NULL）。
 * 返回值：
 *   0  - 计算成功；
 *   -1 - 发件箱为空/未就绪、身份摘要全零或模型版本无效。
 */
int tl_early_domain(const tl_lock_outbox *,unsigned char out[32]);
/* UTC仅冻结UUIDv7排序时间；原始来源时间不改。每次最多转交一条。
 *
 * 功能：核对身份域一致后，将早期队列队头单条事件冻结导入时间、派生确定性 UUIDv7 并幂等转交至主发件箱隔离区。
 * 参数：
 *   [1] 已就绪的早期来源队列指针（不可为 NULL）。
 *   [2] 已就绪且已挂载独立隔离区（reserves_ready）的主发件箱指针（不可为 NULL）。
 *   [3] 当前可信 UTC 毫秒时间戳（仅当队头尚未冻结 import_ms 时持久化绑定，范围 2024-01-01..2099-12-31）。
 * 返回值：
 *   1  - 成功转交一条事件至主队列隔离区并从早期队列原子确认移除；
 *   0  - 早期队列已空，或下游主队列背压（本条保留在早期队列中，待下次主循环重试）；
 *   -1 - 句柄未就绪、身份域不匹配、时间绑定失败或下游拒绝导入。
 * 安全约束：
 *   每次调用最多处理一条记录避免阻塞主循环；先冻结 import_ms 落盘再导入，确保掉电后重试派生出完全相同的
 *   source_id 与 3 个 message_ids，使主发件箱可按 UUID 严格幂等去重。
 */
int tl_early_import_one(tl_early_store *,tl_lock_outbox *,uint64_t trusted_now_ms);
#endif
