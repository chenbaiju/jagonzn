#include "jagonzn_format.h"
#undef snprintf
#undef vsnprintf
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <limits.h>
static void compare(const char *format, ...)
{
    char expected[256], actual[260];
    va_list args, copy;
    int size, result;
    size_t capacity;
    va_start(args, format); va_copy(copy, args);
    size = vsnprintf(expected, sizeof(expected), format, copy); va_end(copy);
    assert(size >= 0 && size < (int)sizeof(expected));
    for (capacity = 0; capacity <= (size_t)size + 2; ++capacity) {
        memset(actual, 0x55, sizeof(actual)); va_copy(copy, args);
        result = tl_vsnprintf(actual + 2, capacity, format, copy); va_end(copy);
        assert(result == size && actual[0] == 0x55 && actual[1] == 0x55 && actual[capacity + 2] == 0x55);
        if (capacity) {
            size_t count = capacity - 1 < (size_t)size ? capacity - 1 : (size_t)size;
            assert(!memcmp(actual + 2, expected, count) && !actual[count + 2]);
        }
    }
    va_end(args);
}
int main(void)
{
    unsigned i;
    char out[32];
    compare("tc/v1/%s/%s/down/command/%s", "project", "device", "01a12baa-6a7a-7000-8000-000000000001");
    compare("%s", "中文版本"); compare("%s", ""); compare("escaped %% literal");
    for (i = 0; i < 10000; i += 17) compare("%u %02u %08x %08lX", i, i, i, (unsigned long)i);
    compare("%u %lu %lu", UINT_MAX, ULONG_MAX, 4294967295UL);
    compare("%d %08d %12d", INT_MIN, -1, INT_MAX);
    assert(tl_snprintf(NULL, 0, "%s/%u", "device", 42u) == 9);
    assert(tl_snprintf(NULL, 1, "x") == -1);
    assert(tl_snprintf(out, sizeof(out), "%f", 1.0) == -1 && !out[0]);
    assert(tl_snprintf(out, sizeof(out), "%33u", 1u) == -1 && !out[0]);
    assert(tl_snprintf(out, sizeof(out), "%lld", 1LL) == -1 && !out[0]);
    assert(tl_snprintf(out, sizeof(out), "%s", (const char *)NULL) == -1 && !out[0]);
    assert(tl_snprintf(out, sizeof(out), "unfinished %") == -1 && !out[0]);
    puts("fixed formatter vs C stdio/all capacities/guards/UTF8/integer boundaries: PASS");
    return 0;
}
