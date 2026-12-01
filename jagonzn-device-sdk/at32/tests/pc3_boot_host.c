/* 实际PC专用包的启动完整性检查；借用旧宿主的内存Flash适配，不接实板。 */
#define main unused_v2_main
#include "upgrade_host.c"
#undef main
int main(int argc,char **argv)
{
    tl_upgrade_storage storage={read_memory,erase_memory,write_memory,hash_memory,flash+0x12000,NULL};
    tl_upgrade upgrade;
    unsigned char *page;
    if(argc!=2) return 90;
    assert(file_bytes(argv[1],flash,sizeof(flash))==sizeof(flash));
    assert(!tl_upgrade_open(&upgrade,&storage));
    assert(upgrade.manifest.state==TL_UPGRADE_INSTALLED && !upgrade.manifest.compressed_bytes);
    assert(!tl_upgrade_recover(&upgrade,window) && !erases && !writes);
    memcpy(saved,flash,sizeof(flash));
    flash[0x2000+upgrade.manifest.app_bytes-1]^=1;
    assert(tl_upgrade_recover(&upgrade,window)<0 && !erases && !writes);
    memcpy(flash,saved,sizeof(flash));flash[0]^=1;
    assert(tl_upgrade_recover(&upgrade,window)<0 && !erases && !writes);
    memcpy(flash,saved,sizeof(flash));
    page=flash+TL_V2_META_START-0x08000000u;
    put32(page+16,TL_UPGRADE_STAGED);put32(page+1016,tl_upgrade_crc32(page,1016));
    assert(tl_upgrade_open(&upgrade,&storage)<0 && !erases && !writes);
    memcpy(flash,saved,sizeof(flash));put32(page+4,2);put32(page+1016,tl_upgrade_crc32(page,1016));
    assert(tl_upgrade_open(&upgrade,&storage)<0 && !erases && !writes);
    puts("PC3 actual boot/app hash and vector; damaged app/boot, staged permit and v2 format fail closed; no cache or flash writes: PASS");
    return 0;
}
