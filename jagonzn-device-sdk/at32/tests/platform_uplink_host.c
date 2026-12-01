#define _DEFAULT_SOURCE
#include "jagonzn_client.h"
#include "bearssl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/random.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* 专用宿主驱动使用实际转换器、客户端和TLS；此队列不进入板级固件。 */
static tl_test_config config;
static tl_lock_uplink lock;
static tl_lock_message messages[32];
static int connection = -1;
static void append_dn(void *unused, const void *data, size_t size)
{
    (void)unused;
    if (size > sizeof(config.ca_dn) - config.dn_size) exit(90);
    memcpy(config.ca_dn + config.dn_size, data, size); config.dn_size += size;
}
static uint32_t millis(void)
{
    struct timeval now;
    gettimeofday(&now, NULL);
    return (uint32_t)((uint64_t)now.tv_sec * 1000 + now.tv_usec / 1000);
}
static int receive_bytes(unsigned char *data, size_t size)
{
    int result = (int)recv(connection, data, size > 13 ? 13 : size, 0);
    if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return result ? result : -1;
}
static int send_bytes(const unsigned char *data, size_t size)
{
    int result = (int)send(connection, data, size > 17 ? 17 : size, MSG_NOSIGNAL);
    if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return result ? result : -1;
}
static int connect_server(const char *ip, unsigned port)
{
    struct sockaddr_in address;
    connection = socket(AF_INET, SOCK_STREAM, 0);
    if (connection < 0) return -1;
    memset(&address, 0, sizeof(address)); address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &address.sin_addr) != 1 ||
        connect(connection, (struct sockaddr *)&address, sizeof(address))) return -1;
    if (fcntl(connection, F_SETFL, O_NONBLOCK) < 0) return -1;
    return tl_client_connected(millis());
}
int main(int argc, char **argv)
{
    br_x509_decoder_context decoder;
    const br_x509_pkey *key;
    unsigned char der[2048], raw[16];
    char token[80], line[640], id[80], hex[40];
    FILE *file;
    size_t size;
    unsigned count = 0, sent = 0, attempts = 0, port, door, flags, i, byte, copies = 2, diagnostic = 0;
    unsigned long utc;
    int result;
    uint32_t start;
    tl_lock_batch batch;
    static const tl_transport transport = {send_bytes, receive_bytes};
    if (argc != 9 && argc != 10) return 90;
    if (argc == 10) {
        if (!strcmp(argv[9], "once")) copies = 1;
        else if (!strcmp(argv[9], "emit")) copies = 0;
        else if (!strcmp(argv[9], "diagnostic-open")) { copies = 1; diagnostic = 1; }
        else if (!strcmp(argv[9], "diagnostic-unknown")) { copies = 1; diagnostic = 2; }
        else return 90;
    }
    port = (unsigned)strtoul(argv[3], NULL, 10);
    if (!port || port > 65535 || strlen(argv[4]) > 64 || strlen(argv[5]) > 64 ||
        strlen(argv[6]) > 64 || strlen(argv[7]) > 64) return 90;
    /* 凭据只通过stdin进入内存，不出现在命令行、日志或明文文件。 */
    if (!fgets(token, sizeof(token), stdin)) return 90;
    token[strcspn(token, "\r\n")] = 0;
    if (strlen(token) != 64) return 90;
    memcpy(config.token, token, 65); memset(token, 0, sizeof(token));
    file = fopen(argv[1], "rb"); if (!file) return 90;
    size = fread(der, 1, sizeof(der), file); fclose(file);
    br_x509_decoder_init(&decoder, append_dn, NULL);
    br_x509_decoder_push(&decoder, der, size);
    key = br_x509_decoder_get_pkey(&decoder);
    if (!key || key->key_type != BR_KEYTYPE_EC || key->key.ec.qlen != 65) return 90;
    memcpy(config.ca_point, key->key.ec.q, 65);
    strcpy(config.hostname, argv[4]); strcpy(config.project, argv[5]);
    strcpy(config.device, argv[6]); strcpy(config.client_id, argv[7]);
    config.utc = (uint32_t)time(NULL); config.port = (uint16_t)port;
    if (getrandom(config.entropy, sizeof(config.entropy), 0) != sizeof(config.entropy)) return 90;
    config.version = 1; config.ready = TL_TEST_CONFIG_READY;
    start = millis();
    if (tl_client_init(&config, start) ||
        tl_lock_uplink_init(&lock, argv[8], tl_client_next_id, NULL)) return 90;
    if (diagnostic && (tl_client_enable_door_diagnostic() ||
                      tl_client_set_door_state(diagnostic == 1, diagnostic == 1))) return 90;
    while (fgets(line, sizeof(line), stdin)) {
        if (!strncmp(line, "message ", 8)) {
            char *payload;
            unsigned long kind = strtoul(line + 8, &payload, 10);
            if (payload == line + 8 || *payload++ != ' ' || kind > TL_MQTT_TAMPER_NOTICE || count == 32) return 90;
            payload[strcspn(payload, "\r\n")] = 0;
            size = strlen(payload);
            if (!size || size >= sizeof(messages[count].json)) return 90;
            messages[count].kind = (unsigned)kind;
            messages[count].size = size;
            memcpy(messages[count].json, payload, size + 1);
            printf("{\"kind\":%lu,\"body\":%s}\n", kind, payload);
            ++count;
            continue;
        } else if (sscanf(line, "sensor %79s %lu %u", id, &utc, &door) == 3) {
            result = tl_lock_uplink_sensor(&lock, id, (uint32_t)utc, door, &batch);
        } else if (sscanf(line, "record %79s %39s %u", id, hex, &flags) == 3) {
            if (strlen(hex) != 32) return 90;
            for (i = 0; i < 16; ++i) {
                if (sscanf(hex + i*2, "%2x", &byte) != 1) return 90;
                raw[i] = (unsigned char)byte;
            }
            result = tl_lock_uplink_record(&lock, id, raw, 16, flags, &batch);
        } else return 90;
        if (result < 0 || count + batch.count > 32) return 90;
        for (i = 0; i < batch.count; ++i) {
            messages[count++] = batch.messages[i];
            printf("{\"kind\":%u,\"body\":%s}\n", batch.messages[i].kind, batch.messages[i].json);
        }
    }
    if (!count && !diagnostic) return 90;
    if (!copies) {
        printf("{\"emitted\":%u}\n", count);
        memset(config.token, 0, sizeof(config.token)); return 0;
    }
    if (count && tl_client_submit_lock(&messages[0]) != 1) return 90;
    sent = count ? 1 : 0; fflush(stdout);
    if (connect_server(argv[2], port)) return 91;
    /* 首次投递后精确重放同一批输出；由平台历史独立证明幂等。 */
    while ((uint32_t)(millis() - start) < (diagnostic ? 60000u : 30000u)) {
        if (tl_client_poll(&transport, millis())) {
            close(connection); tl_client_disconnected();
            if (++attempts > 1 || connect_server(argv[2], port)) break;
        }
        if (diagnostic) {
            if (diagnostic == 1 && tl_diagnostics.reports_acked >= 2 && tl_client_set_door_state(1, 0)) return 90;
            if (tl_diagnostics.reports_acked >= (diagnostic == 1 ? 4u : 2u)) {
                printf("{\"diagnostic\":true,\"acked\":%u,\"reconnects\":%u}\n",
                       tl_diagnostics.reports_acked, tl_diagnostics.reconnects);
                close(connection); memset(config.token, 0, sizeof(config.token)); return 0;
            }
        } else if (tl_diagnostics.reports_acked == sent) {
            if (sent == count*copies) {
                printf("{\"acked\":%u,\"distinctMessages\":%u,\"reconnects\":%u}\n",
                       sent, count, tl_diagnostics.reconnects);
                close(connection); memset(config.token, 0, sizeof(config.token)); return 0;
            }
            if (tl_client_submit_lock(&messages[sent % count]) != 1) break;
            ++sent;
        }
        usleep(1000);
    }
    printf("{\"failed\":true,\"tlsError\":%u,\"mqttError\":%u,\"acked\":%u}\n",
           tl_diagnostics.tls_error, tl_diagnostics.mqtt_error, tl_diagnostics.reports_acked);
    if (connection >= 0) close(connection);
    memset(config.token, 0, sizeof(config.token)); return 92;
}
