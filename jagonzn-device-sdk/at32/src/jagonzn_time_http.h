/*
 * 文件职责：L3A 自主启动签名授时 HTTP/1.1 报文编解码接口头文件。
 * 所属层级：L3A 授时传输协议层，供 jagonzn_time_ch395.c（及主机单元测试）调用。
 * 依赖说明：依赖长效配置定义（jagonzn_long_config.h，提供 hostname 与 time_port）。
 * 协议与内存约束：
 *   - 零动态内存分配，所有缓冲由调用方按固定上界提供；
 *   - 请求固定为 POST /device/bootstrap/time，Content-Type: application/octet-stream，载荷固定 80 字节；
 *   - 响应总长严格受限于 512 字节（响应头不超过 352 字节 + 固定 Content-Length: 160 字节签名时间正文）。
 */
#ifndef TL_TIME_HTTP_H
#define TL_TIME_HTTP_H
#include "jagonzn_long_config.h"
/* 无动态分配；请求含80字节挑战，响应总长最多512字节。 */

/*
 * 功能：基于已校验的长效配置与 80 字节授时挑战，构造完整的 HTTP/1.1 POST 请求报文。
 * 参数：
 *   1. 第 1 参数（const tl_long_config *）：长效配置指针（用于读取 hostname、time_port 并执行合法性校验），不可为 NULL。
 *   2. 第 2 参数（const unsigned char [80]）：80 字节二进制授时请求挑战（TLTQ 格式），不可为 NULL。
 *   3. 第 3 参数（unsigned char *）：输出 HTTP 请求报文缓冲区首地址，不可为 NULL。
 *   4. 第 4 参数（size_t）：输出缓冲区容量（字节），调用方须提供至少 320 字节。
 *   5. 第 5 参数（size_t *）：输出实际写入的 HTTP 请求总字节数（仅成功时写入），不可为 NULL。
 * 返回值：0 表示编码成功；-1 表示参数空、缓冲不足 320 字节、长效配置校验失败或拼接溢出。
 * 调用前置：无特殊硬件前置，可在宿主测试或 MCU 自主启动期直接调用。
 */
int tl_time_http_request(const tl_long_config *,const unsigned char request[80],unsigned char *,size_t,size_t *);

/*
 * 功能：对流式累积的 HTTP 响应字节进行严格防走私解析，并提取指向 160 字节签名授时正文的零拷贝指针。
 * 1完整、0等待、-1拒绝；成功返回输入中160字节签名响应的位置。
 * 参数：
 *   1. 第 1 参数（const unsigned char *）：当前已累积接收到的 HTTP 响应原始字节首地址，不可为 NULL。
 *   2. 第 2 参数（size_t）：当前已累积接收的字节长度，最大允许 512 字节。
 *   3. 第 3 参数（const unsigned char **）：输出指针地址；仅当返回 1 时写入指向输入缓冲内 160 字节正文的指针，不可为 NULL。
 * 返回值：
 *   -  1：已收到合法 HTTP/1.0 或 HTTP/1.1 200 响应且完整接收 160 字节正文（*body 已指向正文起点）；
 *   -  0：响应头或 160 字节正文尚未接收完整，调用方应继续从网络读入后续字节后再次调用；
 *   - -1：参数非法、总长超过 512B、响应头超 352B、非 200 状态码、含 Transfer-Encoding、
 *         缺少/重复/非 160 的 Content-Length 或正文超长等协议违规。
 * 调用前置：输入缓冲区在调用方读取完 *body 所指 160 字节前必须保持有效且不被改写。
 */
int tl_time_http_response(const unsigned char *,size_t,const unsigned char **);
#endif
