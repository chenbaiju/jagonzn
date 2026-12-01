/*
 * 文件职责：Jagonzn L3B 熵状态演进层 —— 前向安全持久化秘密状态推进与 32 字节 DRBG 种子派生接口。
 *
 * 所属层次与前置依赖：
 * - 位于 L3B 启动安全材料层，向上为启动会话（jagonzn_startup_session）提供每次不可回放的
 *   32 字节密码学随机材料（用于签名时间挑战 Nonce 及 BearSSL HMAC-DRBG 初始化）；
 * - 向下依赖防回滚且认证加密的种子存储后端（tl_entropy_storage，典型实现为 jagonzn_seed_store +
 *   jagonzn_seed_counter）。
 *
 * 安全定位与边界：
 * - 本模块实现的是“先提交新状态、后输出衍生材料（Commit-Before-Output）”的前向安全状态演进；
 * - 并非物理真随机数（TRNG）采集器，也不负责初始种子生成或 Flash 读保护；所有安全前提依赖
 *   产线置备的 256 位真随机初值、硬件 FAP/sLib 保护与不可回退硬件单调计数器。
 */
#ifndef TL_ENTROPY_STATE_H
#define TL_ENTROPY_STATE_H
#include <stddef.h>
/* 首次状态须由可信置备的256位密码学随机种子提供，禁止UID/时钟/固定种子。
 * 存储必须认证加密、防未授权回滚；advance为比较旧值后原子提交。
 * 每次调用先提交新状态才输出32字节，调用者可据此初始化DRBG。
 * 这是秘密状态演进，不是物理熵采集；不提供初始种子或硬件存储保护。
 *
 * 回调字段说明（返回 0 表示成功，非 0 表示失败）：
 * - context : 底层加密种子存储上下文指针（如 tl_seed_store *）；
 * - read    : 读出当前最新 32 字节秘密状态种子（底层应先校验硬件保护、认证加密及单调计数器）；
 * - advance : 比较并原子推进（仅当持久化状态仍为 old_seed 时消耗不可回用序号并持久化 next_seed）。 */
typedef struct {
 void *context;
 int (*read)(void *,unsigned char seed[32]);
 int (*advance)(void *,const unsigned char old_seed[32],const unsigned char next_seed[32]);
} tl_entropy_storage;
/*
 * 功能：读取当前秘密熵状态，通过 HMAC-SHA256 域分离派生下一代状态与本次输出材料，先原子提交新状态再释放 32 字节输出。
 * 参数：
 *   [1] 熵状态持久化存储端口指针（不可为 NULL，read 与 advance 回调均不可为空）。
 *   [2] 32 字节设备配置身份摘要（不可为 NULL，不得全零，不得与 output 重叠，参与 HMAC 域绑定）。
 *   [3] 输出 32 字节随机材料缓冲区（不可为 NULL，供调用方生成 Nonce 或播种 HMAC-DRBG）。
 * 返回值：
 *   0  - 新状态已原子提交落盘，且 32 字节独立派生材料已安全写入 output；
 *   -1 - 参数为空、缓冲区重叠、identity 或读取旧种子全零、存储读取失败或 advance 原子提交失败。
 * 安全约束：
 *   1. 严格满足 Commit-Before-Output：若 advance 失败，绝不输出任何材料且保证 output 保持全零；
 *   2. 前向安全与输出隔离：next 使用标签 "TL-ENTROPY-NEXT-v1"，output 使用标签 "TL-ENTROPY-OUTPUT-v1"；
 *   3. 函数返回前通过 volatile 强制擦除栈上 old、next 与 material 三个敏感缓冲区。
 */
int tl_entropy_next(const tl_entropy_storage *,const unsigned char identity[32],unsigned char output[32]);
#endif
