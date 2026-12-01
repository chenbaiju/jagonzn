/*
 * 文件实现概述：Jagonzn L3B AT32F415 片内 Flash 2048 槽一次性半字单调防重放计数器实现。
 *
 * 单调编码与前缀完整性不变量（区间 0x08018800..0x08019800，共 2048 个 uint16_t 半字）：
 * - 合法布局必须严格满足“前 n 个半字非 0xFFFF（已消耗，写入 0x0000），后 2048 - n 个半字全为 0xFFFF（未消耗）”；
 * - 扫描若在出现首个 0xFFFF 之后又发现非 0xFFFF 半字（空洞/乱序烧写/位翻转损坏），立即返回 -1 拒绝服务；
 * - 仅提供顺序单槽半字编程（FLASH_ProgramHalfWord 写 0），不提供任何页擦除逻辑，实现运行态物理单调不可逆。
 *
 * 烧写门控与编译模式：
 * - 每次烧写（burn）前均实时调用 tl_slib_material_read(c->identity, &m) 复核芯片 FAP/sLib 硬件保护与
 *   预期设备身份，确认有效后立即用 volatile 擦除栈上临时材料 m，再核对当前计数等于 expected 并编程第 expected 槽；
 * - 烧写前后执行 tl_port_watchdog() 喂狗，并强制执行 FLASH_Lock()；烧写后重扫全表确认新计数精确为 expected + 1；
 * - 定义 TL_SEED_COUNTER_HOST 时切入宿主机单元测试桩，便于离线测试满上限、空洞损坏及写故障处理。
 */
#include "jagonzn_seed_counter.h"
#include <string.h>
#ifdef TL_SEED_COUNTER_HOST
/* 宿主机仿真测试桩：按槽位下标（0..2047）模拟读取半字与一次性编程置零。 */
extern uint16_t tl_counter_test_read(unsigned);
extern int tl_counter_test_program(unsigned);
#else
#include "jagonzn_board_port.h"
#endif
/*
 * 全表扫描 2048 个一次性半字槽位并统计当前单调计数值：
 * - 遇到 0xFFFF 标记进入未消耗后缀区（empty = 1）；
 * - 若未消耗区之后再次出现非 0xFFFF 值，判定为存储空洞或非法篡改，立即返回 -1；
 * - 全部合法时将已消耗前缀槽位数（0..2048）写入 *out 并返回 0。
 */
static int count(void *unused,uint32_t *out){unsigned i,n=0,empty=0;(void)unused;if(!out)return -1;
 for(i=0;i<TL_SEED_COUNTER_LIMIT;i++){uint16_t v;
#ifdef TL_SEED_COUNTER_HOST
 v=tl_counter_test_read(i);
#else
 v=*(volatile const uint16_t *)(TL_SEED_COUNTER_BASE+2*i);
#endif
 if(v==0xffff)empty=1;else{if(empty)return -1;n++;}
 }*out=n;return 0;
}
/*
 * 不可逆消耗第 expected 个半字槽位，将单调计数器从 expected 推进至 expected + 1：
 * 1. 检查上下文非空、未达 2048 上限，并实时通过 tl_slib_material_read 复核硬件读保护/sLib 与设备身份；
 * 2. 立即使用 volatile 指针彻底擦除栈上临时 sLib 材料 m（防止根密钥驻留栈帧）；
 * 3. 调用 count 核对当前真实计数严格等于 expected（防过时或越界消耗）；
 * 4. 喂看门狗后解锁 Flash，将地址 TL_SEED_COUNTER_BASE + 2 * expected 的半字编程为 0x0000，重新上锁并喂狗；
 * 5. 再次全表扫描 count 确认最终计数值精确为 expected + 1 且前缀完整，否则返回 -1。
 */
static int burn(void *context,uint32_t expected){uint32_t actual;tl_slib_context *c=context;tl_slib_material m;int result;
 if(!c||expected>=TL_SEED_COUNTER_LIMIT||tl_slib_material_read(c->identity,&m))return -1;
 {volatile unsigned char *p=(volatile unsigned char *)&m;size_t n=sizeof(m);while(n--)*p++=0;}
 if(count(0,&actual)||actual!=expected)return -1;
#ifdef TL_SEED_COUNTER_HOST
 result=tl_counter_test_program(expected);
#else
 tl_port_watchdog();FLASH_Unlock();result=FLASH_ProgramHalfWord(TL_SEED_COUNTER_BASE+2*expected,0)==FLASH_PRC_DONE?0:-1;FLASH_Lock();tl_port_watchdog();
#endif
 if(result||count(0,&actual)||actual!=expected+1)return -1;
 return 0;
}
/* 绑定 sLib 身份上下文并导出只读计数（read）与单调烧写（burn）接口，不暴露任何擦除入口。 */
int tl_seed_counter_init(tl_slib_context *c,tl_seed_counter *out){if(!c||!out)return -1;out->context=c;out->read=count;out->burn=burn;return 0;}
