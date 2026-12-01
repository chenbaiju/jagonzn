/*
 * 文件职责：L2A 层锁具敏感用户凭证（密码/卡用户）AES-256-GCM 密文解封接口。
 * 模块关系：位于云端命令解析与锁控计划生成（jagonzn_lock_control）之间；
 * 复用命令日志模块的域隔离摘要回调（tl_journal_digest）从设备私钥材料派生对称密钥，
 * 将平台下行的 50 字节加密信封解封为内存中的 tl_lock_request，避免明文 PIN/卡号经下行通道裸传；
 * 本模块不直接访问 Flash 或锁控串口。
 */
#ifndef JAGONZN_LOCK_SEAL_H
#define JAGONZN_LOCK_SEAL_H
#include "jagonzn_lock_control.h"
#include "jagonzn_lock_journal.h"

/*
 * 功能：校验并解封平台下行的 v1 用户凭证密文信封，输出锁控用户注册请求结构。
 * 协议与安全约定：
 * - v1 密文布局（共 50 字节）：12 字节 OS 随机 nonce + 22 字节用户负载密文 + 16 字节 GCM 标签。
 * - AAD 绑定协议域前缀（"Jagonzn/JG-M01/user/v1"）、客户端 UUIDv7 requestId 及命令名；
 *   请求身份须由调用方另行在命令日志中持久去重防重放。
 * - 设备密钥派生绑定项目/设备，禁止明文 PIN 下行；平台 commandId 由受理后生成，与 requestId 分离。
 * 参数：
 * - 参数 1（derive）：32 字节域隔离密钥派生回调，内部以域标签 "sealed-user-key/v1" 派生 AES-256 密钥。
 * - 参数 2（context）：透传给 derive 回调的上下文指针（允许为 NULL，视具体回调实现而定）。
 * - 参数 3（id）：客户端生成的 36 字符规范 UUIDv7 requestId 文本，用于 AAD 认证绑定。
 * - 参数 4（name）：命令名字符串，仅支持 "registerPasswordUser" 或 "registerCardUser"，用于 AAD 与类型核验。
 * - 参数 5（sealed）：50 字节加密信封切片（[0..11] nonce、[12..33] 密文、[34..49] GCM tag）。
 * - 参数 6（request）：输出解封后的锁控请求结构体指针；失败时会被 volatile 清零以防明文残留。
 * 返回值：
 * - 0：解封成功，GCM 标签、命令类型及字段合法性均通过校验，request 已填充；
 * - TL_LOCK_INVALID（-1）：空指针、requestId 长度不为 36、命令名不支持、密钥派生失败、
 *   GCM 认证失败、密文内凭证类型与命令名不符，或密码数值大于 999999 / 保留字节非零。
 * 调用前置：调用方须验证 requestId 的 UUIDv7 合法性与新鲜窗口，并在写串口前完成 requestId 持久去重；
 * 使用完 request 生成计划后，调用方须及时擦除栈上的 request 副本。
 */
int tl_lock_seal_open(tl_journal_digest, void *, const char *, const char *,
    const unsigned char [50], tl_lock_request *);
#endif
