#include "jagonzn_lock_uplink.h"
#include <stdio.h>
#include <string.h>
#include <assert.h>

static tl_lock_uplink ctx;
static unsigned counter, mode;
static int next_id(void *unused, char id[37])
{
    (void)unused;
    if (mode == 1) return -1;
    if (mode == 2) { strcpy(id, "invalid"); return 0; }
    snprintf(id, 37, "01a12400-0000-7000-8000-%012u", mode == 3 ? 1 : ++counter);
    return 0;
}
static void output(int result, const tl_lock_batch *batch)
{
    unsigned i;
    printf("{\"result\":%d,\"door\":%u,\"known\":%u,\"messages\":[", result, ctx.door, ctx.door_known);
    for (i = 0; i < batch->count; ++i) {
        const tl_lock_message *msg = &batch->messages[i];
        unsigned char a[768], b[768], tiny[4], guarded[772];
        size_t j, total;
        int size = tl_lock_message_encode(msg, a, sizeof(a), "host_project", "jg_m01_test", 10, 0);
        int retry = tl_lock_message_encode(msg, b, sizeof(b), "host_project", "jg_m01_test", 10, 1);
        char key[65];
        memset(key, 'k', 64); key[64] = 0;
        assert(tl_lock_message_encode(msg, b, sizeof(b), key, key, 10, 0) > 0);
        retry = tl_lock_message_encode(msg, b, sizeof(b), "host_project", "jg_m01_test", 10, 1);
        assert(size > 0 && size == retry && a[0] == 0x32 && b[0] == 0x3A);
        assert(!memcmp(a+1, b+1, (size_t)size-1));
        assert(tl_lock_message_encode(msg, tiny, sizeof(tiny), "p", "d", 10, 0) < 0);
        assert(tl_lock_message_encode(msg, b, sizeof(b), "bad/key", "d", 10, 0) < 0);
        assert(tl_lock_message_encode(msg, b, sizeof(b), "p", "d", 0, 0) < 0);
        for (j = 0; j < (size_t)size; ++j) {
            memset(guarded, 0xAA, sizeof(guarded));
            assert(tl_lock_message_encode(msg, guarded+2, j, "host_project", "jg_m01_test", 10, 0) < 0);
            assert(guarded[0] == 0xAA && guarded[1] == 0xAA && guarded[j+2] == 0xAA && guarded[j+3] == 0xAA);
            assert(tl_mqtt_frame(a, j, sizeof(a), &total) == 0);
        }
        assert(tl_mqtt_frame(a, (size_t)size, sizeof(a), &total) == 1 && total == (size_t)size);
        printf("%s{\"kind\":%u,\"body\":%s,\"wire\":\"", i ? "," : "", msg->kind, msg->json);
        for (j = 0; j < (size_t)size; ++j) printf("%02x", a[j]);
        printf("\"}");
    }
    puts("]}");
}
int main(void)
{
    char line[256], id[80], hex[128], version[80];
    unsigned long utc;
    unsigned door, valid, i, n;
    int result;
    unsigned char raw[64];
    tl_lock_batch batch;
    while (fgets(line, sizeof(line), stdin)) {
        memset(&batch, 0, sizeof(batch)); result = -99;
        if (sscanf(line, "init %79s", version) == 1) {
            counter = mode = 0; result = tl_lock_uplink_init(&ctx, version, next_id, NULL);
        } else if (sscanf(line, "mode %u", &mode) == 1) result = 0;
        else if (sscanf(line, "sensor %79s %lu %u", id, &utc, &door) == 3)
            result = tl_lock_uplink_sensor(&ctx, id, (uint32_t)utc, door, &batch);
        else if (sscanf(line, "tamper %79s %lu %u", id, &utc, &valid) == 3) {
            unsigned bit;
            memset(raw,0,16);
            for(i=0;i<4;++i) { raw[i]=(unsigned char)(utc>>(8*i));raw[4+i]=(unsigned char)(valid>>(8*i)); }
            for(i=0;i<15;++i) { raw[15]^=raw[i]; for(bit=0;bit<8;++bit) raw[15]=(raw[15]>>1)^((raw[15]&1)?0x8C:0); }
            result=tl_lock_uplink_record(&ctx,id,raw,16,TL_LOCK_TAMPER_NOTICE,&batch);
        }
        else if (sscanf(line, "record %79s %127s %u", id, hex, &valid) == 3) {
            n = (unsigned)strlen(hex)/2;
            for (i = 0; i < n; ++i) { unsigned byte; assert(sscanf(hex+2*i, "%2x", &byte) == 1); raw[i] = (unsigned char)byte; }
            result = tl_lock_uplink_record(&ctx, id, raw, n, valid, &batch);
        }
        output(result, &batch);
    }
    return 0;
}
