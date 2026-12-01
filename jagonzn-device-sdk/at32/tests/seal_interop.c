#include "jagonzn_client.h"
#include "jagonzn_lock_seal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static tl_test_config config;
static const char *configuration_path;
static void initialize(const char *project)
{
    FILE *file=fopen(configuration_path,"rb"); assert(file);
    assert(fread(&config,1,sizeof(config),file)==sizeof(config) && fgetc(file)==EOF); fclose(file);
    assert(sizeof(config)==700 && offsetof(tl_test_config,utc_millis)==698 && !config.ready && config.version==2);
    config.ready=TL_TEST_CONFIG_READY; strcpy(config.project,project);
    assert(!tl_client_init(&config,0xFFFFFFF0u));
}
int main(int argc,char **argv)
{
    static const char id[]="01a12baa-6a7a-7000-8000-000000000001";
    const char *name;
    unsigned char bytes[50];
    tl_lock_request request;
    FILE *input;
    unsigned i;
    assert(argc==4); configuration_path=argv[3]; name=argv[2]; input=fopen(argv[1],"rb"); assert(input);
    assert(fread(bytes,1,sizeof(bytes),input)==sizeof(bytes) && fgetc(input)==EOF); fclose(input);
    initialize("host_project");
    assert(tl_client_time(0x20)==1791770001047ULL);
    assert(tl_client_time(0x10)==1791770001031ULL); /* 只读投影不倒拨内部时钟。 */
    tl_client_update_clock(0x20); assert(tl_client_time(0x21)==1791770001048ULL);
    assert(!tl_lock_seal_open(tl_client_journal_digest,NULL,id,name,bytes,&request));
    assert(request.user_id==9 && request.enabled==1 && request.week_mask==127);
    if (!strcmp(name,"registerPasswordUser")) assert(!memcmp(request.secret,"001234",6));
    else assert(!memcmp(request.card,"\x00\x12\x34\xab",4));
    for(i=0;i<sizeof(bytes);++i) {
        bytes[i]^=1;
        assert(tl_lock_seal_open(tl_client_journal_digest,NULL,id,name,bytes,&request)<0);
        assert(!request.user_id && !request.secret[0]); bytes[i]^=1;
    }
    initialize("other_project");
    assert(tl_lock_seal_open(tl_client_journal_digest,NULL,id,name,bytes,&request)<0);
    puts("Python cryptography -> actual client HMAC -> BearSSL GCM / all modified bytes / project binding / fractional clock: PASS");
    return 0;
}
