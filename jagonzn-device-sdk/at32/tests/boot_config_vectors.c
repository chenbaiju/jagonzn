#include "jagonzn_boot_config.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char flash[2][1024], saved[2][1024], scratch[1024];
static int budget=-1, reads_fail;
static int step(void) { if(budget==0)return -1; if(budget>0)--budget; return 0; }
static int rd(void *c,unsigned p,unsigned o,void *v,size_t n) {
 (void)c; assert(p<2&&o+n<=1024); if(reads_fail)return -1; memcpy(v,flash[p]+o,n); return 0;
}
static int erase(void *c,unsigned p) {
 unsigned i;(void)c;assert(p<2);for(i=0;i<1024;i++){if(step())return -1;flash[p][i]=255;}return 0;
}
static int program(void *c,unsigned p,unsigned o,const void *v,size_t n) {
 const unsigned char *b=v;size_t i;(void)c;assert(p<2&&o+n<=1024);
 for(i=0;i<n;i++){if(step())return -1;assert((flash[p][o+i]&b[i])==b[i]);flash[p][o+i]&=b[i];}return 0;
}
static int key_source(void *p,const unsigned char *identity,unsigned char *key){(void)identity;if(p)return -1;memset(key,0xa5,32);return 0;}
int main(void){tl_config_storage store={0,rd,erase,program};unsigned char envelope[836],identity[32],nonce[12]={1};tl_long_config c,out;tl_boot_config_source source;size_t n;const unsigned char *g;int cut;
 memset(&source,0,sizeof(source));source.storage=&store;source.identity[0]=1;source.key=key_source;source.page=scratch;source.envelope=envelope;
 memset(&c,0,sizeof(c));strcpy(c.hostname,"mqtt.example.test");strcpy(c.project,"project_1");strcpy(c.device,"device_1");strcpy(c.client_id,"client_1");strcpy(c.credential_ref,"slot:fixture");strcpy(c.model,"1.1.0");c.ip[0]=192;c.ip[1]=168;c.ip[2]=1;c.ip[3]=99;c.port=18883;c.time_port=18884;c.dn_size=1;c.ca_dn[0]=48;g=br_ec_p256_m31.generator(BR_EC_secp256r1,&n);assert(n==65);memcpy(c.ca_point,g,65);memcpy(c.time_point,g,65);
 memset(flash,255,sizeof(flash));assert(!tl_boot_config_save(&source,&c,nonce));assert(!tl_boot_config_load(&source,&out,identity));assert(!memcmp(&out,&c,sizeof(c))&&identity[0]==1);memcpy(saved,flash,sizeof(flash));
 nonce[0]=2;c.port=18884;
 for(cut=0;cut<=2048;cut++){memcpy(flash,saved,sizeof(flash));budget=cut;(void)tl_boot_config_save(&source,&c,nonce);budget=-1;assert(!tl_boot_config_load(&source,&out,identity));assert(out.port==18883||out.port==18884);assert(!memcmp(flash[0],saved[0],1024));}
 source.key_context=&source;memset(identity,0x77,32);assert(tl_boot_config_load(&source,&out,identity)==-1&&identity[0]==0x77);
 puts("PASS: authenticated configuration persisted and loaded through production crypto; 2049 erase/write interruption points; old page preserved and missing protected key rejected");return 0;}
