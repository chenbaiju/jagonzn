#include "jagonzn_mqtt.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void contains(const unsigned char *bytes, size_t length, const char *text)
{
    size_t i, size = strlen(text);
    for (i = 0; i + size <= length; ++i)
        if (!memcmp(bytes + i, text, size)) return;
    assert(!"Missing expected wire bytes");
}

int main(void)
{
    const char *token = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *id = "01993c89-7b21-7a31-8f90-aabbccddeeff";
    unsigned char bytes[512], retry[512], tiny[4] = {0};
    unsigned char ack[] = {0x40, 0x02, 0x00, 0x01};
    unsigned char joined[] = {0x20,2,0,0, 0x40,2,0,1};
    unsigned char bad[] = {0x30,0xFF,0xFF,0xFF,0xFF,0};
    unsigned char nonminimal[] = {0x30,0x80,0x00};
    char longkey[65];
    size_t frame, i;
    int length, other;
    memset(longkey, 'x', 64); longkey[64] = 0;
    length = tl_mqtt_connect(bytes, sizeof(bytes), "project_1", "device_1", "jg-m01", token);
    assert(length > 0 && bytes[0] == 0x10);
    assert(!memcmp(bytes+2, "\x00\x04MQTT\x04\xc2\x00\x1e", 10));
    contains(bytes, (size_t)length, "project_1/device_1");
    contains(bytes, (size_t)length, token);
    assert(tl_mqtt_connect(bytes, sizeof(bytes), "bad/key", "device_1", "jg-m01", token) < 0);
    assert(tl_mqtt_connect(bytes, sizeof(bytes), "project_1", "device_1", "jg-m01", "short") < 0);
    assert(tl_mqtt_connect(tiny, sizeof(tiny), "project_1", "device_1", "jg-m01", token) < 0);
    assert(tl_mqtt_connect(bytes, sizeof(bytes), longkey, longkey, "jg-m01", token) > 0);
    length = tl_mqtt_online(bytes, sizeof(bytes), "project_1", "device_1", id,
                            "2026-10-09T10:00:00Z", 1, 0);
    other = tl_mqtt_online(retry, sizeof(retry), "project_1", "device_1", id,
                           "2026-10-09T10:00:00Z", 1, 1);
    assert(length > 0 && length == other && bytes[0] == 0x32 && retry[0] == 0x3A);
    assert(!memcmp(bytes+1, retry+1, (size_t)length-1));
    contains(bytes, (size_t)length, "tc/v1/project_1/device_1/up/property/report");
    contains(bytes, (size_t)length, "\"payload\":{\"online\":true}");
    length = tl_mqtt_status_version(bytes, sizeof(bytes), "project_1", "device_1", id,
        "2026-10-09T10:00:00Z", "1.0.0", 1, 0, 4294967295u, 1, 1, 11, 0);
    assert(length > 0 && bytes[0] == 0x32);
    contains(bytes, (size_t)length, "\"modelVersion\":\"1.0.0\"");
    contains(bytes, (size_t)length,
        "\"payload\":{\"online\":true,\"doorOpen\":false,\"unlockCount\":4294967295,\"bleConnected\":true}");
    length = tl_mqtt_status_version(bytes, sizeof(bytes), "project_1", "device_1", id,
        "2026-10-09T10:00:00Z", "1.0.0", 0, 0, 0, 0, 0, 12, 0);
    assert(length > 0);
    contains(bytes, (size_t)length, "\"payload\":{\"online\":true}");
    assert(tl_mqtt_status_version(bytes, sizeof(bytes), "project_1", "device_1", id,
        "2026-10-09T10:00:00Z", "1.0.0", 0, 1, 0, 0, 0, 12, 0) < 0);
    assert(tl_mqtt_model_version_valid("65535.65535.65535"));
    assert(!tl_mqtt_model_version_valid("65536.0.0"));
    assert(!tl_mqtt_model_version_valid("99999999999999999999999999999999.0.0"));
    assert(!tl_mqtt_model_version_valid("01.0.0"));
    other = tl_mqtt_status_version(retry, sizeof(retry), "project_1", "device_1", id,
        "2026-10-09T10:00:00Z", "65535.65535.65535", 1, 1, 4294967295u, 0, 1, 12, 0);
    assert(other > 0);
    contains(retry, (size_t)other, "\"doorOpen\":true,\"unlockCount\":4294967295,\"bleConnected\":false");
    assert(tl_mqtt_status_version(retry, (size_t)other-1, "project_1", "device_1", id,
        "2026-10-09T10:00:00Z", "65535.65535.65535", 1, 1, 4294967295u, 0, 1, 12, 0) < 0);
    other = tl_mqtt_status_version(retry, sizeof(retry), "project_1", "device_1", id,
        "2026-10-09T10:00:00Z", NULL, 0, 0, 0, 0, 0, 12, 1);
    assert(other > 0 && retry[0] == 0x3A);
    contains(retry, (size_t)other, "\"payload\":{\"online\":true}");
    for (i = 0; i < (size_t)length; ++i)
        assert(tl_mqtt_frame(bytes, i, sizeof(bytes), &frame) == 0);
    assert(tl_mqtt_frame(bytes, (size_t)length, sizeof(bytes), &frame) == 1 && frame == (size_t)length);
    assert(tl_mqtt_online(bytes, sizeof(bytes), "project_1", "device_1", id,
                           "2026-02-29T10:00:00Z", 1, 0) < 0);
    assert(tl_mqtt_online(bytes, sizeof(bytes), "project_1", "device_1", id,
                           "2026-10-09T24:00:00Z", 1, 0) < 0);
    assert(tl_mqtt_online(bytes, sizeof(bytes), "project_1", "device_1", id,
                           "2026-10-09T10:00:00Z", 0, 0) < 0);
    assert(tl_mqtt_subscribe(bytes, sizeof(bytes), "project_1", "device_1", 2) > 0 && bytes[0] == 0x82);
    contains(bytes, sizeof(bytes), "tc/v1/project_1/device_1/down/#");
    assert(tl_mqtt_frame(ack, sizeof(ack), 16, &frame) == 1 && frame == 4);
    assert(tl_mqtt_frame(joined, sizeof(joined), 16, &frame) == 1 && frame == 4);
    assert(tl_mqtt_frame(bad, sizeof(bad), sizeof(bytes), &frame) < 0);
    assert(tl_mqtt_frame(nonminimal, sizeof(nonminimal), sizeof(bytes), &frame) < 0);
    assert(tl_mqtt_frame(joined, sizeof(joined), 3, &frame) < 0);
    puts("MQTT wire, identity, retry, timestamp and every-split vectors passed");
    return 0;
}
