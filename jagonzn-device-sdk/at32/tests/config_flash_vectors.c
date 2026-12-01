#include "jagonzn_config_flash.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char flash[2][1024], saved[2][1024], scratch[1024], id[32];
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
static unsigned watchdog_calls;
static uint32_t selected_base=TL_CONFIG_FLASH_BASE;
static unsigned page_for(uint32_t a,size_t n){assert(a>=selected_base&&a+n<=selected_base+2048);return (a-selected_base)/1024;}
int tl_config_flash_test_read(uint32_t a,void *p,size_t n){return rd(0,page_for(a,n),(a-selected_base)%1024,p,n);}
int tl_config_flash_test_erase(uint32_t a){assert(!(a&1023));return erase(0,page_for(a,1024));}
int tl_config_flash_test_halfword(uint32_t a,uint16_t v){unsigned char bytes[2];assert(!(a&1));bytes[0]=(unsigned char)v;bytes[1]=(unsigned char)(v>>8);return program(0,page_for(a,2),(a-selected_base)%1024,bytes,2);}
void tl_config_flash_test_watchdog(void){watchdog_calls++;}
int main(void) {
 tl_config_storage store;tl_config_flash_context context;unsigned slot;int cut,result;
 assert(!tl_config_flash_init(&context,0,&store));
 assert(store.erase(store.context,0)==-1);
 assert(!tl_config_flash_init(&context,1,&store));
 assert(store.erase(store.context,2)==-1);
 assert(store.program(store.context,0,1024,"xx",2)==-1);
 assert(store.program(store.context,0,1,"xx",2)==-1);
 memset(flash,255,sizeof(flash));id[0]=1;
 assert(tl_config_load(&store,id,scratch,&slot)==0);
 assert(tl_config_save(&store,id,"old",4,scratch)==1);memcpy(saved,flash,sizeof(flash));
 for(cut=0;cut<=2048;cut++) {
  memcpy(flash,saved,sizeof(flash));budget=cut;
  result=tl_config_save(&store,id,"new",4,scratch);budget=-1;
  assert(tl_config_load(&store,id,scratch,&slot)==1);
  assert(!memcmp(scratch+48,"old",4)||!memcmp(scratch+48,"new",4));
  assert(!memcmp(flash[0],saved[0],1024));
  if(result==1)assert(!memcmp(scratch+48,"new",4));
 }
 assert(tl_config_load(&store,id,scratch,&slot)==1&&slot==1);
 flash[1][50]^=1;assert(tl_config_load(&store,id,scratch,&slot)==1&&slot==0);
 memcpy(flash,saved,sizeof(flash));memcpy(flash[1],flash[0],1024);
 assert(tl_config_load(&store,id,scratch,&slot)==-2);
 assert(tl_config_save(&store,id,"new",4,scratch)==-2);
 memcpy(flash,saved,sizeof(flash));id[0]=2;
 assert(tl_config_load(&store,id,scratch,&slot)==0);
 assert(tl_config_save(&store,id,"new",4,scratch)==-3);id[0]=1;
 memcpy(flash,saved,sizeof(flash));flash[0][4]=2;
 assert(tl_config_load(&store,id,scratch,&slot)==0);
 assert(tl_config_save(&store,id,"new",4,scratch)==-3);
 memcpy(flash,saved,sizeof(flash));reads_fail=1;
 assert(tl_config_load(&store,id,scratch,&slot)==-1);
 assert(tl_config_save(&store,id,"new",4,scratch)==-1);reads_fail=0;
 assert(tl_config_save(&store,id,"new",0,scratch)==-1);
 assert(tl_config_save(&store,id,"new",961,scratch)==-1);
 assert(tl_config_save(&store,id,scratch,4,scratch)==-1);
 assert(tl_config_load(&store,scratch,scratch,&slot)==-1);
 assert(watchdog_calls>0);
 selected_base=TL_EARLY_FLASH_BASE;assert(!tl_early_flash_init(&context,0,&store));assert(store.erase(store.context,0)<0);
 assert(!tl_early_flash_init(&context,1,&store));assert(!store.erase(store.context,0));assert(!store.program(store.context,0,0,"xx",2));
 assert(store.erase(store.context,2)<0);context.base=0x0801f000u;assert(store.erase(store.context,0)<0);

 puts("PASS: board Flash whitelist/readonly/alignment/watchdog plus 2049 erase/program interruption points, corruption fallback, identity/version refusal, ambiguous generation, IO and length bounds");
 return 0;
}
