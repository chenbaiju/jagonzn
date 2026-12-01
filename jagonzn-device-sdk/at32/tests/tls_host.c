#include "jagonzn_bearssl_profile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/random.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static unsigned char dn[512];
static size_t dn_size;
static void append_dn(void *context, const void *data, size_t size)
{
    (void)context;
    if (size > sizeof(dn) - dn_size) exit(90);
    memcpy(dn + dn_size, data, size); dn_size += size;
}
static int receive_bytes(void *context, unsigned char *data, size_t size)
{
    return (int)recv(*(int *)context, data, size, 0);
}
static int send_bytes(void *context, const unsigned char *data, size_t size)
{
    return (int)send(*(int *)context, data, size, MSG_NOSIGNAL);
}
int main(int argc, char **argv)
{
    br_ssl_client_context client;
    br_x509_minimal_context certificates;
    br_x509_decoder_context decoder;
    br_x509_trust_anchor anchor;
    br_sslio_context stream;
    unsigned char der[2048], buffer[2048], entropy[32], reply[4];
    struct sockaddr_in address;
    const br_x509_pkey *key;
    FILE *file;
    size_t size;
    unsigned long utc;
    int socket_fd, result;
    if (argc != 6) return 90;
    file = fopen(argv[1], "rb"); if (!file) return 90;
    size = fread(der, 1, sizeof(der), file); fclose(file);
    br_x509_decoder_init(&decoder, append_dn, NULL);
    br_x509_decoder_push(&decoder, der, size);
    key = br_x509_decoder_get_pkey(&decoder);
    if (!key || key->key_type != BR_KEYTYPE_EC) return 90;
    memset(&anchor, 0, sizeof(anchor));
    anchor.dn.data = dn; anchor.dn.len = dn_size;
    anchor.flags = BR_X509_TA_CA; anchor.pkey = *key;
    tl_bearssl_profile(&client, &certificates, &anchor, 1);
    utc = strtoul(argv[3], NULL, 10);
    br_x509_minimal_set_time(&certificates, (uint32_t)(utc / 86400 + 719528),
                            (uint32_t)(utc % 86400));
    br_ssl_engine_set_buffer(&client.eng, buffer, sizeof(buffer), 0);
    if (strcmp(argv[5], "no-entropy")) {
        if (getrandom(entropy, sizeof(entropy), 0) != sizeof(entropy)) return 90;
        br_ssl_engine_inject_entropy(&client.eng, entropy, sizeof(entropy));
        memset(entropy, 0, sizeof(entropy));
    }
    if (!br_ssl_client_reset(&client, argv[2], 0)) {
        printf("reset rejected, TLS error=%d\n", br_ssl_engine_last_error(&client.eng));
        return 2;
    }
    socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET; address.sin_port = htons((uint16_t)atoi(argv[4]));
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(socket_fd, (struct sockaddr *)&address, sizeof(address))) return 90;
    br_sslio_init(&stream, &client.eng, receive_bytes, &socket_fd, send_bytes, &socket_fd);
    result = br_sslio_write_all(&stream, "ping", 4);
    if (!result) result = br_sslio_flush(&stream);
    if (!result) result = br_sslio_read_all(&stream, reply, 4);
    close(socket_fd);
    if (result || memcmp(reply, "pong", 4)) {
        printf("handshake/read rejected, TLS error=%d\n", br_ssl_engine_last_error(&client.eng));
        return 2;
    }
    puts("authenticated TLS 1.2 encrypted round-trip passed (2048-byte mono buffer)");
    return 0;
}
