#include "jagonzn_lock_uart.h"
#include <stdio.h>
#include <string.h>
static tl_lock_uart source;
static tl_uart_heartbeat heartbeat;
static tl_lock_uplink uplink;
static unsigned identity = 0x1000;
static int next_id(void *unused, char out[37])
{
    (void)unused;
    snprintf(out, 37, "01a12400-0000-7000-8001-%012x", ++identity);
    return 0;
}
int main(void)
{
    char line[256], source_id[37];
    unsigned byte, known, door, valid, i;
    unsigned long tick;
    unsigned char raw[16];
    tl_lock_batch batch;
    int result;
    tl_lock_uart_init(&source);
    if (tl_lock_uplink_init(&uplink, "1.1.0", next_id, NULL)) return 1;
    while (fgets(line, sizeof(line), stdin)) {
        if (sscanf(line, "byte %lu %x", &tick, &byte) == 2) {
            result = tl_lock_uart_byte(&source, (unsigned char)byte, (uint32_t)tick, &heartbeat);
            printf("{\"result\":%d,\"count\":%lu,\"utc\":%lu,\"path\":%u,\"occurred\":%u}\n",
                   result, (unsigned long)heartbeat.unlock_count, (unsigned long)heartbeat.utc,
                   heartbeat.path, heartbeat.occurred);
        } else if (!strncmp(line, "diag", 4)) {
            printf("{\"diag\":[");
            for (i = 0; i < TL_UART_DIAGNOSTIC_WORDS; ++i)
                printf("%s%lu", i ? "," : "", (unsigned long)tl_board_uart[i]);
            puts("]}");
        } else if (sscanf(line, "record %36s %u %u", source_id, &known, &door) == 3) {
            result = tl_lock_uart_record(&heartbeat, known, door, raw, &valid);
            memset(&batch, 0, sizeof(batch));
            if (result == 1) result = tl_lock_uplink_record(&uplink, source_id, raw, 16, valid, &batch);
            printf("{\"result\":%d,\"messages\":[", result);
            for (i = 0; i < batch.count; ++i)
                printf("%s{\"kind\":%u,\"body\":%s}", i ? "," : "", batch.messages[i].kind, batch.messages[i].json);
            puts("]}");
        } else return 2;
    }
    return 0;
}
