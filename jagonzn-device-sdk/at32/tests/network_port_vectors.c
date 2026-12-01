#include "jagonzn_network_port.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned i;
    unsigned char seen[16384];
    uint16_t sequence = 0;
    /* 两次完整16位回绕；每轮动态端口用尽前，旧四元组不能提前复用。 */
    for (i = 0; i < 131072u; ++i) {
        uint16_t port;
        if (!(i & 16383u)) memset(seen, 0, sizeof(seen));
        port = tl_network_source_port(&sequence);
        assert(port >= 49152u && port == (uint16_t)(49152u + (i & 16383u)));
        assert(!seen[port - 49152u]);
        seen[port - 49152u] = 1;
        if (!((i + 1u) & 65535u)) assert(sequence == 0);
    }
    puts("dynamic TCP source ports: range, no early tuple reuse, and counter wrap PASS");
    return 0;
}
