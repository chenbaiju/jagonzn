#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "jagonzn_stack_watermark.h"

int main(void)
{
    uint32_t space[2050], before[2050];
    volatile uint32_t *base=space+1, *top=base+2048;
    uintptr_t active=(uintptr_t)(top-16);
    memset(space, 0x11, sizeof(space));
    memcpy(before,space,sizeof(space));
    assert(tl_stack_paint(base,top,active+1)==-1);
    assert(tl_stack_paint(base,top,(uintptr_t)(base+16))==-1);
    assert(tl_stack_paint(base,top+1,active)==-1);
    assert(!memcmp(space,before,sizeof(space)));
    assert(!tl_stack_paint(base,top,active));
    assert(space[0]==before[0] && space[2049]==before[2049]);
    assert(tl_stack_written_lower_bound(base,top,top-48)==0);
    base[1000]=0;
    assert(tl_stack_written_lower_bound(base,top,top-48)==(2048-1000)*4);
    base[0]=0;
    assert(tl_stack_written_lower_bound(base,top,top-48)==8192);
    puts("stack watermark bounds, rejection, guard and touched lower bound: PASS");
    return 0;
}
