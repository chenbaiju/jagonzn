#include "jagonzn_door.h"
#include <stdio.h>
#include <string.h>
int main(void)
{
    tl_door_source source;
    char line[80]; unsigned level, known, open; unsigned long ticks;
    int result;
    memset(&source, 0, sizeof(source));
    while (fgets(line, sizeof(line), stdin)) {
        if (sscanf(line, "init %u", &level) == 1) result = tl_door_init(&source, level);
        else if (sscanf(line, "sample %lu %u", &ticks, &level) == 2)
            result = tl_door_sample(&source, (uint32_t)ticks, level);
        else if (sscanf(line, "read %lu", &ticks) == 1) {
            tl_door_read(&source, (uint32_t)ticks, &known, &open);
            printf("{\"result\":0,\"known\":%u,\"doorOpen\":%u}\n", known, open);
            continue;
        } else return 90;
        printf("{\"result\":%d,\"known\":%u,\"doorOpen\":%u}\n", result, source.known, source.door_open);
    }
    return 0;
}
