#include "jagonzn_upgrade.h"
#include "puff_stream.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char flash[0x20000],window[8192],saved[0x20000],payload[0x10000],compressed[0xC800];
static unsigned erases,writes;
static long cut=-1;
static int read_memory(void *unused,uint32_t address,void *out,size_t size)
{ (void)unused; if(address<0x08000000u || address>0x08020000u || size>0x08020000u-address) return -1; memcpy(out,flash+address-0x08000000u,size); return 0; }
static int erase_memory(void *unused,uint32_t address)
{
    (void)unused; assert(!(address&1023)); assert((address>=TL_V2_APP_START && address<TL_V2_APP_START+TL_V2_APP_BYTES) ||
        (address>=TL_V2_META_START && address<TL_V2_META_START+2048));
    if(cut==0) return -1;
    ++erases; memset(flash+address-0x08000000u,255,1024); return 0;
}
static int write_memory(void *unused,uint32_t address,const unsigned char *bytes,size_t size)
{
    size_t i;
    (void)unused; assert(!(address&1) && !(size&1));
    assert((address>=TL_V2_APP_START && address+size<=TL_V2_APP_START+TL_V2_APP_BYTES) ||
        (address>=TL_V2_META_START && address+size<=TL_V2_META_START+2048));
    for(i=0;i<size;++i) {
        if(cut==0) return -1;
        if(cut>0) --cut;
        assert((flash[address-0x08000000u+i]&bytes[i])==bytes[i]); flash[address-0x08000000u+i]=bytes[i]; ++writes;
    }
    return 0;
}
static void hash_bytes(const unsigned char *bytes,size_t size,unsigned char out[32])
{ br_sha256_context hash; br_sha256_init(&hash); br_sha256_update(&hash,bytes,size); br_sha256_out(&hash,out); }
static int hash_memory(void *unused,uint32_t address,size_t size,unsigned char out[32])
{ (void)unused; if(address<0x08000000u || address>0x08020000u || size>0x08020000u-address) return -1; hash_bytes(flash+address-0x08000000u,size,out); return 0; }
static void put32(unsigned char *p,uint32_t n)
{ unsigned i; for(i=0;i<4;++i) p[i]=(unsigned char)(n>>(i*8)); }
static void metadata(const tl_upgrade_manifest *m,unsigned page)
{
    unsigned char *p=flash+TL_V2_META_START-0x08000000u+page*1024;
    memset(p,255,1024); put32(p,0x32554C54u); put32(p+4,2); put32(p+8,1); put32(p+12,m->generation);
    put32(p+16,m->state); put32(p+20,m->app_bytes); put32(p+24,m->compressed_bytes);
    memcpy(p+28,m->app_sha256,32); memcpy(p+60,m->compressed_sha256,32); memcpy(p+92,m->boot_sha256,32);
    put32(p+1016,tl_upgrade_crc32(p,1016)); put32(p+1020,0x43554C54u);
}
static int emit_memory(void *context,unsigned char byte)
{ size_t *count=context; if(*count>=sizeof(payload)) return -1; payload[(*count)++]=byte; return 0; }
static size_t file_bytes(const char *path,unsigned char *out,size_t capacity)
{ FILE *f=fopen(path,"rb"); size_t size; if(!f) exit(90); size=fread(out,1,capacity,f); if(fgetc(f)!=EOF) exit(90); fclose(f); return size; }
int main(int argc,char **argv)
{
    tl_upgrade_storage storage={read_memory,erase_memory,write_memory,hash_memory,flash+0x12000,NULL};
    tl_upgrade upgrade;
    tl_upgrade_manifest manifest;
    size_t app_size,compressed_size,count=0;
    unsigned i;
    int result;
    if(argc==3 && !strcmp(argv[1],"package")) {
        assert(file_bytes(argv[2],flash,sizeof(flash))==sizeof(flash));
        assert(!tl_upgrade_open(&upgrade,&storage) && upgrade.manifest.state==TL_UPGRADE_INSTALLED);
        erases=writes=0; assert(!tl_upgrade_recover(&upgrade,window) && !erases && !writes);
        assert(!tl_inflate(window,emit_memory,&count,storage.cache,upgrade.manifest.compressed_bytes,upgrade.manifest.app_bytes));
        assert(count==upgrade.manifest.app_bytes && !memcmp(payload,flash+0x2000,count));
        puts("actual native Boot/application/package metadata/shared ABI hash/decoded cache: PASS");
        return 0;
    }
    if(argc!=4) return 90;
    compressed_size=file_bytes(argv[2],compressed,sizeof(compressed)); app_size=(size_t)strtoul(argv[3],NULL,10);
    if(!strcmp(argv[1],"inflate")) {
        result=tl_inflate(window,emit_memory,&count,compressed,compressed_size,app_size);
        printf("result=%d count=%lu\n",result,(unsigned long)count);
        if(!result) { unsigned char digest[32]; hash_bytes(payload,count,digest); for(i=0;i<32;++i) printf("%02x",digest[i]); puts(""); }
        return 0;
    }
    memset(flash,255,sizeof(flash)); memset(flash,0xA5,8192); memset(flash+0x1F000,0x69,4096);
    memcpy(flash+0x12000,compressed,compressed_size);
    assert(!tl_inflate(window,emit_memory,&count,compressed,compressed_size,app_size) && count==app_size);
    assert(app_size>=8);
    memset(&manifest,0,sizeof(manifest)); manifest.generation=1; manifest.state=TL_UPGRADE_STAGED;
    manifest.app_bytes=(uint32_t)app_size; manifest.compressed_bytes=(uint32_t)compressed_size;
    hash_bytes(payload,app_size,manifest.app_sha256); hash_bytes(compressed,compressed_size,manifest.compressed_sha256);
    hash_bytes(flash,8192,manifest.boot_sha256); metadata(&manifest,0);
    assert(!tl_upgrade_open(&upgrade,&storage)); erases=writes=0;
    assert(tl_upgrade_recover(&upgrade,window)==TL_UPGRADE_REVIEW_REQUIRED && !erases && !writes);
    assert(!tl_upgrade_arm(&upgrade));
    assert(!tl_upgrade_open(&upgrade,&storage)); memcpy(saved,flash,sizeof(flash));
    assert(!tl_upgrade_recover(&upgrade,window) && !memcmp(flash+0x2000,payload,app_size));
    assert(!memcmp(flash,saved,8192) && !memcmp(flash+0x12000,saved+0x12000,0xC800) && !memcmp(flash+0x1F000,saved+0x1F000,4096));
    erases=writes=0; assert(!tl_upgrade_open(&upgrade,&storage)); assert(!tl_upgrade_recover(&upgrade,window) && !erases && !writes);
    puts("recover / app hash / vector / protected boot-cache-logs / installed no writes: PASS");
    flash[0x2000]^=1; erases=writes=0;
    assert(tl_upgrade_recover(&upgrade,window)==TL_UPGRADE_REVIEW_REQUIRED && !erases && !writes);
    puts("installed damage requires explicit recovery / staged alone has no install permission: PASS");
    memcpy(flash,saved,sizeof(flash)); flash[0x12000]^=1; assert(!tl_upgrade_open(&upgrade,&storage)); erases=0;
    assert(tl_upgrade_recover(&upgrade,window)==-4 && !erases);
    puts("modified compressed cache refused before erase: PASS");
    memcpy(flash,saved,sizeof(flash)); manifest.state=TL_UPGRADE_ARMED; manifest.generation=3;
    manifest.app_sha256[0]^=1; metadata(&manifest,0); assert(!tl_upgrade_open(&upgrade,&storage)); erases=0;
    assert(tl_upgrade_recover(&upgrade,window)==-6 && !erases); manifest.app_sha256[0]^=1;
    puts("wrong decoded hash refused before erase: PASS");
    for(i=0;i<=app_size+2048;++i) {
        memcpy(flash,saved,sizeof(flash)); cut=(long)i; assert(!tl_upgrade_open(&upgrade,&storage));
        result=tl_upgrade_recover(&upgrade,window); assert(result<=0); cut=-1;
        assert(!tl_upgrade_open(&upgrade,&storage));
        if(upgrade.manifest.state==TL_UPGRADE_INSTALLING) {
            erases=writes=0;
            assert(tl_upgrade_recover(&upgrade,window)==TL_UPGRADE_REVIEW_REQUIRED && !erases && !writes);
            assert(!tl_upgrade_arm(&upgrade));
        }
        assert(!tl_upgrade_recover(&upgrade,window));
        assert(!memcmp(flash+0x2000,payload,app_size) && !memcmp(flash,saved,8192) && !memcmp(flash+0x1F000,saved+0x1F000,4096));
    }
    puts("all consume-permit/application byte cuts / reboot pauses / explicit same-image resume: PASS");
    return 0;
}
