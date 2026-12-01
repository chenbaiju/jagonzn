#include "jagonzn_upgrade.h"
#include "jagonzn_storage_layout.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned char flash[0x20000], window[8192];
static unsigned writes;
static int read_flash(void *ctx, uint32_t address, void *out, size_t size)
{
    (void)ctx;
    if (address < 0x08000000u || address > 0x08020000u || size > 0x08020000u-address) return -1;
    memcpy(out, flash+address-0x08000000u, size); return 0;
}
static int reject_erase(void *ctx, uint32_t address)
{ (void)ctx; (void)address; ++writes; return -1; }
static int reject_write(void *ctx, uint32_t address, const unsigned char *data, size_t size)
{ (void)ctx; (void)address; (void)data; (void)size; ++writes; return -1; }
static void digest(const unsigned char *data, size_t size, unsigned char out[32])
{ br_sha256_context h; br_sha256_init(&h); br_sha256_update(&h,data,size); br_sha256_out(&h,out); }
static int hash_flash(void *ctx, uint32_t address, size_t size, unsigned char out[32])
{
    (void)ctx;
    if (address < 0x08000000u || address > 0x08020000u || size > 0x08020000u-address) return -1;
    digest(flash+address-0x08000000u,size,out); return 0;
}
static void put32(unsigned char *p, uint32_t n)
{ unsigned i; for (i=0;i<4;++i) p[i]=(unsigned char)(n>>(8*i)); }
static void metadata(unsigned version, unsigned bytes, unsigned compressed)
{
    unsigned char *p=flash+0x1e800;
    memset(p,255,1024); put32(p,0x32554c54u); put32(p+4,version); put32(p+8,1);
    put32(p+12,1); put32(p+16,TL_UPGRADE_INSTALLED); put32(p+20,bytes); put32(p+24,compressed);
    digest(flash+0x2000,bytes,p+28); digest((const unsigned char *)"",0,p+60); digest(flash,8192,p+92);
    put32(p+1016,tl_upgrade_crc32(p,1016)); put32(p+1020,0x43554c54u);
}
int main(void)
{
    tl_upgrade u;
    const tl_upgrade_storage s={read_flash,reject_erase,reject_write,hash_flash,flash+0x12000,NULL};
    assert(TL_V2_APP_BYTES==0x15000u);
    assert(TL_STORE_PAGES==8u);
    assert(tl_store_page_address(0)==0x0801f000u && tl_store_page_address(3)==0x0801fc00u);
    assert(tl_store_page_address(4)==0x08019800u && tl_store_page_address(7)==0x0801a400u);
    assert(TL_V2_APP_START+TL_V2_APP_BYTES==0x08017000u);
    assert(tl_store_page_address(4)>=0x08019800u && tl_store_page_address(7)+1024u<=0x0801cc00u);
    memset(flash,255,sizeof(flash)); memset(flash,0xa5,8192); memset(flash+0x2000,0x5a,0x15000);
    put32(flash+0x2000,0x20007fc0u); put32(flash+0x2004,0x08002009u);
    metadata(3,0x14000,0); assert(tl_upgrade_open(&u,&s)!=0);
    metadata(2,0x10000,0); assert(tl_upgrade_open(&u,&s)!=0);
    metadata(4,0x15000,0); assert(!tl_upgrade_open(&u,&s));
    assert(!tl_upgrade_recover(&u,window) && !writes);
    flash[0x16fff]^=1; assert(tl_upgrade_recover(&u,window)!=0 && !writes); flash[0x16fff]^=1;
    metadata(4,0x15000,1); assert(tl_upgrade_open(&u,&s)!=0);
    metadata(4,0x15000,0); put32(flash+0x2004,0x08017001u); metadata(4,0x15000,0);
    assert(!tl_upgrade_open(&u,&s)); assert(tl_upgrade_recover(&u,window)!=0 && !writes);
    puts("layout4: valid image; reject old layouts, corruption, cache and outside vector; no writes: PASS");
    return 0;
}
