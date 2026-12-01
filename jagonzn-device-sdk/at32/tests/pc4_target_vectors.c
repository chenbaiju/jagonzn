/* 从标准输入检查完整镜像，仅输出通过/失败，不打印凭据或持久记录。 */
#include "jagonzn_upgrade.h"
#include "jagonzn_storage_layout.h"
#include "bearssl.h"
#include <stdio.h>
#include <string.h>
static unsigned char image[0x20000],window[8192];
static unsigned writes;
static int rd(void *c,uint32_t a,void *out,size_t n)
{ (void)c;if(a<0x08000000u||a>0x08020000u||n>0x08020000u-a)return -1;memcpy(out,image+a-0x08000000u,n);return 0; }
static int erase(void *c,uint32_t a){(void)c;(void)a;++writes;return -1;}
static int wr(void *c,uint32_t a,const unsigned char *p,size_t n)
{(void)c;(void)a;(void)p;(void)n;++writes;return -1;}
static int hash(void *c,uint32_t a,size_t n,unsigned char out[32])
{
 br_sha256_context h;(void)c;if(a<0x08000000u||a>0x08020000u||n>0x08020000u-a)return -1;
 br_sha256_init(&h);br_sha256_update(&h,image+a-0x08000000u,n);br_sha256_out(&h,out);return 0;
}
int main(void)
{
 tl_upgrade u;const tl_upgrade_storage storage={rd,erase,wr,hash,image+0x12000,NULL};
 if(fread(image,1,sizeof(image),stdin)!=sizeof(image)||fgetc(stdin)!=EOF)return 2;
 if(TL_STORE_PAGES!=8u||tl_store_page_address(4)!=0x08019800u||
    tl_store_page_address(7)!=0x0801a400u||tl_upgrade_open(&u,&storage)||
    tl_upgrade_recover(&u,window)||writes)return 3;
 puts("layout4 snapshot target: Boot/app hash, vector and installed metadata valid; no writes: PASS");
 return 0;
}
