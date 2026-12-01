/*
 * 文件实现概述：Jagonzn L3B AT32F415 片内 Flash 双页物理存储适配器实现。
 *
 * 运行环境与编译模式：
 * - 真机模式（默认）：直接映射 AT32F415 主 Flash 地址读取，使用标准库 FLASH_Unlock /
 *   FLASH_ErasePage / FLASH_ProgramHalfWord / FLASH_Lock 执行擦写，并在擦写前后及每个半字
 *   编程迭代中调用 tl_port_watchdog() 喂狗，防止 Flash 阻塞等待触发硬件看门狗复位。
 * - 宿主机单元测试模式（定义 TL_CONFIG_FLASH_HOST）：全部读写擦与喂狗路由至测试桩函数，
 *   便于离线验证越界拒绝、半字对齐、只读保护及掉电故障注入。
 *
 * 安全不变量：
 * - 白名单基址校验：valid() 仅接受三个已审查分区基址且严格检查 page < 2 与无溢出页内偏移；
 * - 显式写门控：write_enabled == 0 时 erase_page 与 program 一律拒绝；
 * - 异常必上锁：半字编程循环中任一步骤失败立即跳出，始终执行 FLASH_Lock() 恢复 Flash 写保护。
 */
#include "jagonzn_config_flash.h"
#include <string.h>
#ifdef TL_CONFIG_FLASH_HOST
/* 宿主机仿真测试桩接口：由测试向量提供，模拟片内 Flash 读、页擦除、半字编程与喂狗行为。 */
extern int tl_config_flash_test_read(uint32_t,void *,size_t);
extern int tl_config_flash_test_erase(uint32_t);
extern int tl_config_flash_test_halfword(uint32_t,uint16_t);
extern void tl_config_flash_test_watchdog(void);
#define WATCHDOG() tl_config_flash_test_watchdog()
#else
#include "jagonzn_board_port.h"
#define WATCHDOG() tl_port_watchdog()
#endif
/* 上下文初始化魔数（ASCII "CFGP"），用于阻断未初始化或被破坏的上下文结构执行 Flash 操作。 */
#define INITIALIZED 0x43464750u
/*
 * 统一边界与白名单门控检查：
 * - 校验上下文非空且 initialized == INITIALIZED；
 * - 校验 base 严格属于三大固定受控分区之一；
 * - 校验逻辑页号 page < 2（仅允许 0 或 1），且页内区间 [offset, offset+size] 完全落于 1024 字节页内。
 */
static int valid(void *p,unsigned page,unsigned offset,size_t size){tl_config_flash_context *c=p;return c&&c->initialized==INITIALIZED&&(c->base==TL_CONFIG_FLASH_BASE||c->base==TL_EARLY_FLASH_BASE||c->base==TL_SEED_FLASH_BASE)&&page<2&&offset<=1024&&size<=1024-offset;}
/*
 * 逻辑页读取回调：校验输出非空、长度非零及页边界后，从 base + page*1024 + offset 读出 n 字节。
 * 真机模式下片内 Flash 线性内存映射，直接 memcpy 即可；返回 0 成功，-1 失败。
 */
static int read_page(void *ctx,unsigned page,unsigned offset,void *out,size_t n){
 uint32_t address;if(!out||!n||!valid(ctx,page,offset,n))return -1;
 address=((tl_config_flash_context *)ctx)->base+page*1024+offset;
#ifdef TL_CONFIG_FLASH_HOST
 return tl_config_flash_test_read(address,out,n);
#else
 memcpy(out,(const void *)address,n);return 0;
#endif
}
/*
 * 逻辑页整页擦除回调：
 * - 强制要求整页范围合法且 write_enabled 非零；
 * - 擦除前后均喂看门狗；真机模式下解锁 Flash、擦除单页并立即重新上锁，仅 FLASH_PRC_DONE 返回 0。
 */
static int erase_page(void *ctx,unsigned page){
 tl_config_flash_context *c=ctx;uint32_t address;int result;
 if(!valid(ctx,page,0,1024)||!c->write_enabled)return -1;
 address=c->base+page*1024;WATCHDOG();
#ifdef TL_CONFIG_FLASH_HOST
 result=tl_config_flash_test_erase(address);
#else
 FLASH_Unlock();result=FLASH_ErasePage(address)==FLASH_PRC_DONE?0:-1;FLASH_Lock();
#endif
 WATCHDOG();return result;
}
/*
 * 逻辑页半字编程回调：
 * - 强制校验写使能、页内边界，以及 offset 与长度 n 均为偶数（AT32F415 Flash 最小写入粒度为 16 位半字）；
 * - 按小端序拼装每 2 字节为 uint16_t 顺序写入，每次迭代喂看门狗；
 * - 任意半字编程失败立即中止循环，退出前始终重新 FLASH_Lock() 并喂狗。
 */
static int program(void *ctx,unsigned page,unsigned offset,const void *bytes,size_t n){
 tl_config_flash_context *c=ctx;const unsigned char *p=bytes;uint32_t address;size_t i;int result=0;
 if(!p||!n||!valid(ctx,page,offset,n)||!c->write_enabled||(offset&1)||(n&1))return -1;
 address=((tl_config_flash_context *)ctx)->base+page*1024+offset;
#ifndef TL_CONFIG_FLASH_HOST
 FLASH_Unlock();
#endif
 for(i=0;i<n;i+=2){uint16_t value=(uint16_t)((unsigned)p[i]|(unsigned)p[i+1]<<8);WATCHDOG();
#ifdef TL_CONFIG_FLASH_HOST
  if(tl_config_flash_test_halfword(address+(uint32_t)i,value)){result=-1;break;}
#else
  if(FLASH_ProgramHalfWord(address+(uint32_t)i,value)!=FLASH_PRC_DONE){result=-1;break;}
#endif
 }
#ifndef TL_CONFIG_FLASH_HOST
 FLASH_Lock();
#endif
 WATCHDOG();return result;
}
/* 内部统一初始化：严格限定 allow_write 只能取 0 或 1，写入初始化魔数并绑定指定分区基址与操作表。 */
static int init(tl_config_flash_context *ctx,unsigned allow_write,tl_config_storage *out,uint32_t base){
 if(!ctx||!out||allow_write>1)return -1;
 ctx->initialized=INITIALIZED;ctx->write_enabled=allow_write;ctx->base=base;
 out->context=ctx;out->read=read_page;out->erase=erase_page;out->program=program;return 0;
}

/* 公开分区初始化入口：分别将上下文锁定到配置区、早期来源区、加密种子区物理基址。 */
int tl_config_flash_init(tl_config_flash_context *ctx,unsigned allow_write,tl_config_storage *out){return init(ctx,allow_write,out,TL_CONFIG_FLASH_BASE);}
int tl_early_flash_init(tl_config_flash_context *ctx,unsigned allow_write,tl_config_storage *out){return init(ctx,allow_write,out,TL_EARLY_FLASH_BASE);}

int tl_seed_flash_init(tl_config_flash_context *c,unsigned w,tl_config_storage *s){return init(c,w,s,TL_SEED_FLASH_BASE);}
