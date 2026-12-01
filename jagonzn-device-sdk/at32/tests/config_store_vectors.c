#include "jagonzn_config_store.h"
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
int main(void) {
 tl_config_storage store={0,rd,erase,program};unsigned slot;int cut,result;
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
 puts("PASS: 2049 erase/program interruption points, corruption fallback, identity/version refusal, ambiguous generation, IO and length bounds");
 return 0;
}
