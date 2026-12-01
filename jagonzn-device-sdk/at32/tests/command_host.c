#include "jagonzn_command.h"
#include <stdio.h>
#include <string.h>
static tl_command_cache cache;
static unsigned counter;
static int next_id(void *unused, char out[37])
{
    (void)unused;
    snprintf(out, 37, "01a12400-0000-7000-8001-%012x", ++counter); return 0;
}
int main(void)
{
    char line[1024], topic[256]; unsigned known = 0, door = 0;
    unsigned char packet[768];
    int result, length;
    tl_command_init(&cache);
    while (fgets(line, sizeof(line), stdin)) {
        if (sscanf(line, "state %u %u", &known, &door) == 2) continue;
        if (!strncmp(line, "reset", 5)) { tl_command_init(&cache); continue; }
        if (strncmp(line, "command ", 8)) return 90;
        length = 0;
        if (sscanf(line+8, "%255s %n", topic, &length) != 1 || !length) return 90;
        line[strcspn(line, "\r\n")] = 0;
        result = tl_command_read(&cache, "project", "device", topic, line+8+length,
            strlen(line+8+length), known, door, "2026-10-10T08:00:00Z", next_id, NULL);
        if (result < 0) printf("{\"result\":%d,\"cached\":%u}\n", result, cache.count);
        else {
            unsigned i;
            tl_command_reply *reply = &cache.replies[result-1];
            length = tl_command_reply_encode(reply, packet, sizeof(packet), "project", "device", 42, 0);
            if (length < 0) return 90;
            printf("{\"result\":%d,\"cached\":%u,\"body\":%s,\"packet\":\"", result, cache.count, reply->json);
            for (i = 0; i < (unsigned)length; ++i) printf("%02x", packet[i]);
            printf("\"}\n");
        }
    }
    return 0;
}
