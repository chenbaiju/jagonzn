#include "jagonzn_format.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void rejected(const char *id)
{
    unsigned char raw[16], expected[16];
    uint64_t time = 0x123456789abcdef0ULL;
    memset(raw, 0x5a, sizeof(raw)); memcpy(expected, raw, sizeof(raw));
    assert(tl_uuid7_parse(id, raw, &time) == -1);
    assert(!memcmp(raw, expected, sizeof(raw)) && time == 0x123456789abcdef0ULL);
}
int main(void)
{
    {
        unsigned char ids[32]={0}, query[16]={0};
        ids[31]=1;
        assert(tl_uuid_in(NULL,ids,2)<0 && tl_uuid_in(query,NULL,1)<0);
        assert(!tl_uuid_in(query,NULL,0) && tl_uuid_in(query,ids,2)==1);
        query[15]=1;
        assert(tl_uuid_in(query,ids,2)==1 && !tl_uuid_in(query,ids,1));
        query[15]=2;
        assert(!tl_uuid_in(query,ids,2) && ids[31]==1);
    }
    static const char known[] = "01993c89-7b21-7a31-8f90-aabbccddeeff";
    static const unsigned char bytes[] = {1,0x99,0x3c,0x89,0x7b,0x21,0x7a,0x31,
        0x8f,0x90,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    unsigned char raw[16];
    char id[38]; uint64_t time; unsigned i, c;
    assert(!tl_uuid7_parse(known, raw, &time) && !memcmp(raw, bytes, 16));
    assert(time == 0x01993c897b21ULL);
    tl_uuid_format(bytes, id); assert(!strcmp(id, known));
    assert(!tl_uuid7_parse(known, NULL, NULL));
    assert(!tl_uuid7_parse("00000000-0000-7000-8000-000000000000", NULL, &time) && !time);
    assert(!tl_uuid7_parse("ffffffff-ffff-7fff-bfff-ffffffffffff", NULL, &time) && time == 0xffffffffffffULL);
    rejected(NULL); rejected("");
    strcpy(id, known); id[36] = '0'; id[37] = 0; rejected(id);
    for (i = 0; i < 36; ++i) for (c = 0; c < 256; ++c) {
        int allowed = i == 8 || i == 13 || i == 18 || i == 23 ? c == '-' :
            i == 14 ? c == '7' : i == 19 ? c == '8' || c == '9' || c == 'a' || c == 'b' :
            (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        strcpy(id, known); id[i] = (char)c;
        if (allowed) assert(!tl_uuid7_parse(id, raw, &time));
        else rejected(id);
    }
    puts("UUIDv7 known bytes / 48-bit UTC boundaries / 9216 positional byte cases / failure leaves outputs unchanged: PASS");
    return 0;
}
