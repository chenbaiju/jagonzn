#define _DEFAULT_SOURCE
#include "jagonzn_client.h"
#include "jagonzn_door.h"
#include "bearssl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/random.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <assert.h>

static tl_test_config config;
static int connection;
static tl_door_source sampled_door;
static uint32_t sample_tick;
static unsigned source_mode, gap_injected, source_recovered;
static unsigned record_header_size, record_left;
static unsigned char record_header[5];
static unsigned control_mode, control_calls, control_completed;
static char active_command[37];
static int synthetic_control(void *unused, const char *id, const char *key,
    const tl_command_input *input, char *output, size_t capacity, const char **error)
{
    uint32_t seconds;
    (void)unused; (void)output; (void)capacity;
    *error = "INVALID_INPUT";
    if (strcmp(key,"setRelockDelay") || tl_command_input_keys(input,"seconds") ||
        tl_command_field_uint(input,"seconds",&seconds) || seconds != 5) return -1;
    ++control_calls; strcpy(active_command,id); return 0;
}
static int read_sampled_door(unsigned *known, unsigned *open)
{
    if (source_mode == 4) return -1;
    tl_door_sample(&sampled_door, sample_tick, source_recovered ? 0 : 1);
    *known = source_mode == 3 ? 2 : sampled_door.known;
    *open = sampled_door.door_open;
    return 0;
}
/* 在一条TLS记录收完、客户端尚未解析命令时模拟25ms采样空洞。 */
static void received_record(const unsigned char *data, size_t size)
{
    size_t i;
    for (i = 0; i < size; ++i) {
        if (record_header_size < 5) {
            record_header[record_header_size++] = data[i];
            if (record_header_size == 5)
                record_left = (unsigned)record_header[3] << 8 | record_header[4];
        } else if (--record_left == 0) {
            record_header_size = 0;
            if (source_mode == 2 && !gap_injected && tl_diagnostics.reports_acked == 1) {
                sample_tick += 25; gap_injected = 1;
            }
        }
    }
}
static void append_dn(void *context, const void *data, size_t size)
{
    (void)context;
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
    int result;
    if (size > 13) size = 13;
    result = (int)recv(connection, data, size, 0);
    if (result > 0 && source_mode) received_record(data, (size_t)result);
    if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return result ? result : -1;
}
static int send_bytes(const unsigned char *data, size_t size)
{
    int result;
    if (size > 17) size = 17;
    result = (int)send(connection, data, size, MSG_NOSIGNAL);
    if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return result ? result : -1;
}
static int connect_server(unsigned port)
{
    struct sockaddr_in address;
    connection = socket(AF_INET, SOCK_STREAM, 0);
    memset(&address, 0, sizeof(address)); address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(connection, (struct sockaddr *)&address, sizeof(address))) return -1;
    fcntl(connection, F_SETFL, O_NONBLOCK);
    return tl_client_connected(millis());
}
static unsigned receipt_seen;
static int business_receipt(void *unused,const char *id,const char *version,unsigned kind)
{
    (void)unused;
    assert(!strcmp(id,"01a15d03-2b8f-7911-b343-255865c1492b"));
    assert(!strcmp(version,"1.2.0") && kind<=1); ++receipt_seen; return 0;
}
int main(int argc, char **argv)
{
    br_x509_decoder_context decoder;
    const br_x509_pkey *key;
    unsigned char der[2048];
    FILE *file;
    size_t size;
    struct timeval now;
    uint32_t start;
    void *startup_workspace = NULL;
    unsigned attempts = 0, port, receipt_mode, lock_mode, command_mode, status_mode, sent = 0, i, bit;
    uint32_t status_offset = 0;
    static tl_lock_uplink lock;
    static tl_lock_batch batch;
    unsigned char raw[16] = {0}, crc;
    static const tl_transport transport = {send_bytes, receive_bytes};
    if (argc != 3 && argc != 4) return 90;
    receipt_mode = argc==4 && !strcmp(argv[3],"receipt");
    lock_mode = argc == 4 && !strcmp(argv[3], "lock");
    command_mode = argc == 4 && !strcmp(argv[3], "command");
    status_mode = argc == 4 && !strcmp(argv[3], "status");
    control_mode = argc != 4 ? 0 : !strcmp(argv[3],"control-unknown") ? 2 : !strcmp(argv[3],"control") ? 1 : 0;
    source_mode = argc != 4 ? 0 : !strcmp(argv[3], "door-live") ? 1 :
        !strcmp(argv[3], "door-gap") ? 2 : !strcmp(argv[3], "door-invalid") ? 3 :
        !strcmp(argv[3], "door-failed") ? 4 : 0;
    file = fopen(argv[1], "rb"); if (!file) return 90;
    size = fread(der, 1, sizeof(der), file); fclose(file);
    br_x509_decoder_init(&decoder, append_dn, NULL); br_x509_decoder_push(&decoder, der, size);
    key = br_x509_decoder_get_pkey(&decoder);
    if (!key || key->key_type != BR_KEYTYPE_EC || key->key.ec.qlen != 65) return 90;
    memcpy(config.ca_point, key->key.ec.q, 65);
    strcpy(config.hostname, "jg-m01-test.local"); strcpy(config.project, "host_project");
    strcpy(config.device, "jg_m01_test"); strcpy(config.client_id, "jg-m01-host");
    strcpy(config.token, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    gettimeofday(&now, NULL); config.utc = (uint32_t)now.tv_sec;
    port = (unsigned)atoi(argv[2]); config.port = (uint16_t)port;
    if (getrandom(config.entropy, sizeof(config.entropy), 0) != sizeof(config.entropy)) return 90;
    config.version = 1; config.ready = TL_TEST_CONFIG_READY;
    start = millis();
    assert(!tl_client_is_online());
    assert(tl_client_startup_workspace(sizeof(config), &startup_workspace) == 0);
    assert(startup_workspace != NULL);
    memcpy(startup_workspace, &config, sizeof(config));
    assert(tl_client_init(startup_workspace, start) != 0);
    if (tl_client_init(&config, start)) return 90;
    assert(tl_client_startup_workspace(1, &startup_workspace) != 0);
    assert(!tl_client_is_online());
    if(receipt_mode) {
        assert(!tl_client_enable_door_diagnostic());
        assert(!tl_client_set_receipt_handler(business_receipt,NULL));
    }
    if (command_mode) {
        assert(!tl_client_enable_door_diagnostic());
        assert(!tl_client_set_door_state(1, 1));
    }
    if (status_mode) {
        assert(!tl_client_enable_door_diagnostic());
        assert(!tl_client_set_lock_status(1, 0, 1, 42, 1));
    }
    if (control_mode) {
        assert(!tl_client_set_model_version("1.2.0"));
        assert(tl_client_set_model_version("1.3.0")<0);
        assert(!tl_client_set_command_handler(synthetic_control,NULL));
        assert(!tl_client_set_tick_reader(millis));
    }
    if (source_mode) {
        assert(!tl_client_enable_door_diagnostic());
        assert(!tl_door_init(&sampled_door, 0));
        for (sample_tick = 0; sample_tick <= 1000; sample_tick += 5)
            assert(tl_door_sample(&sampled_door, sample_tick, 1) >= 0);
        sample_tick = 1000;
#ifndef TL_TEST_STALE_SNAPSHOT
        assert(!tl_client_set_door_reader(read_sampled_door));
#else
        (void)read_sampled_door;
#endif
    }
    if (lock_mode) {
        assert(!tl_lock_uplink_init(&lock, "1.1.0", tl_client_next_id, NULL));
        assert(tl_lock_uplink_sensor(&lock, "01a12400-0000-7000-8001-000000000001", config.utc, 0, &batch) == 1);
        assert(tl_client_submit_lock(&batch.messages[0]) == 1);
        assert(tl_client_submit_lock(&batch.messages[0]) == 0);
        sent = 1;
    }
    if (connect_server(port)) return 90;
    while ((uint32_t)(millis()-start) < 12000) {
        if (source_mode) {
            if (!source_recovered && tl_diagnostics.reports_acked >= 2) {
                uint32_t first = sample_tick + 5;
                source_recovered = 1;
                for (sample_tick = first; sample_tick <= first + 1000; sample_tick += 5)
                    assert(tl_door_sample(&sampled_door, sample_tick, 0) >= 0);
                sample_tick -= 5;
            }
            tl_door_sample(&sampled_door, sample_tick, source_recovered ? 0 : 1);
            assert(!tl_client_set_door_state(sampled_door.known, sampled_door.door_open));
        }
        if (status_mode && tl_diagnostics.reports_acked == 1 && !status_offset) {
            assert(!tl_client_set_lock_status(1, 1, 1, 43, 0));
            status_offset = 30001;
        }
        if (tl_client_poll(&transport, millis() + status_offset)) {
            close(connection); tl_client_disconnected();
            assert(!tl_client_is_online());
            if (++attempts > 1 || connect_server(port)) {
                printf("rejected TLS=%u MQTT=%u\n", tl_diagnostics.tls_error, tl_diagnostics.mqtt_error);
                return 2;
            }
        }
        if (lock_mode && tl_diagnostics.reports_acked == sent && sent < 4) {
            if (sent == 1) {
                for (i = 0; i < 4; ++i) raw[i] = (unsigned char)((config.utc+1) >> (i*8));
                raw[4] = 42; raw[8] = 23;
                crc = 0;
                for (i = 0; i < 15; ++i) {
                    crc ^= raw[i];
                    for (bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0x8C : 0);
                }
                raw[15] = crc;
                assert(tl_lock_uplink_record(&lock, "01a12400-0000-7000-8001-000000000002", raw, 16, 0, &batch) == 3);
            }
            assert(tl_client_submit_lock(&batch.messages[sent-1]) == 1); ++sent;
        }
        if (command_mode && tl_diagnostics.reports_acked >= 2) {
            assert(!tl_client_set_door_state(tl_diagnostics.reports_acked >= 4, 0));
        }
        if (control_mode && !control_completed && tl_diagnostics.reports_acked >= 2) {
            if(control_mode==2) {
                assert(tl_client_unknown_command(active_command,millis())>0);
                assert(tl_client_complete_command(active_command,"{}",millis())==0);
            } else assert(tl_client_complete_command(active_command,"{\"seconds\":5}",millis()) > 0);
            control_completed = 1;
        }
        if(receipt_mode && !sent && receipt_seen==3 && tl_diagnostics.reports_acked==1) {
            assert(tl_client_query_receipt("01a15d03-2b8f-7911-b343-255865c1492b","1.2.0",1)==1); sent=1;
        }
        if ((!receipt_mode || receipt_seen==3) && tl_diagnostics.reports_acked == (receipt_mode ? 2u : command_mode ? 6u : lock_mode || source_mode || control_mode ? 4u : status_mode ? 2u : 1u)) {
            assert(tl_client_is_online());
            if (control_mode) assert(control_calls==1 && control_completed);
            printf("QoS1 acked=%u reconnects=%u receipts=%u\n", tl_diagnostics.reports_acked, tl_diagnostics.reconnects,receipt_seen);
            close(connection); return 0;
        }
        usleep(1000);
    }
    close(connection); puts("client timeout"); return 3;
}
