#include "jagonzn_seed_counter.h"
#include "jagonzn_boot_config.h"
#include "jagonzn_early_store.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char profile[288],flash[2][1024],baseline[2][1024];static uint16_t counter_words[2048];static int budget=-1,partial;
unsigned tl_slib_test_uob(void){return 2;}unsigned tl_slib_test_status(void){return 8;}unsigned tl_slib_test_range(void){return 115|(116<<11)|(116<<22);}
int tl_slib_test_read(unsigned char *p,unsigned n){assert(n==288);memcpy(p,profile,n);return 0;}
uint16_t tl_counter_test_read(unsigned i){assert(i<2048);return counter_words[i];}
int tl_counter_test_program(unsigned i){assert(i<2048&&counter_words[i]==0xffff);counter_words[i]=partial?0xff00:0;return partial?-1:0;}
static int step(void){if(!budget)return -1;if(budget>0)budget--;return 0;}
static int rd(void *c,unsigned p,unsigned o,void *out,size_t n){(void)c;assert(p<2&&o+n<=1024);memcpy(out,flash[p]+o,n);return 0;}
static int er(void *c,unsigned p){unsigned i;(void)c;for(i=0;i<1024;i++){if(step())return -1;flash[p][i]=255;}return 0;}
static int wr(void *c,unsigned p,unsigned o,const void *in,size_t n){const unsigned char *b=in;size_t i;(void)c;for(i=0;i<n;i++){if(step())return -1;assert((flash[p][o+i]&b[i])==b[i]);flash[p][o+i]&=b[i];}return 0;}
static int zero(const unsigned char *p){unsigned i;for(i=0;i<32;i++)if(p[i])return 0;return 1;}
int main(int argc,char **argv){tl_slib_context root;tl_slib_material m;tl_seed_counter counter;tl_seed_store state;tl_entropy_storage entropy;tl_config_storage port={0,rd,er,wr};unsigned char initial[108],scratch[1024],output[32],first[32],next[32];unsigned i;uint32_t count;int cut,result;FILE *f;
 assert(argc==5);f=fopen(argv[1],"rb");assert(f&&fread(profile,1,288,f)==288);fclose(f);memcpy(root.identity,profile+8,32);
 memset(flash,255,sizeof(flash));memset(counter_words,255,sizeof(counter_words));assert(!tl_seed_counter_init(&root,&counter));assert(!tl_seed_store_init(&state,root.identity,&port,&counter,&entropy));
 assert(tl_entropy_next(&entropy,root.identity,output)<0&&zero(output));assert(!counter.read(counter.context,&count)&&count==0);
 assert(!tl_slib_material_read(root.identity,&m));assert(!tl_seed_initial(&m,initial));assert(tl_config_save(&port,root.identity,initial,108,scratch)==1);memcpy(baseline,flash,sizeof(flash));
 /* 实际Python安装产物必须被真实C读取器接受，不能只比较Python自生成摘要。 */
 {unsigned char expected[108],id[32],digest[32],domain[32];tl_long_config cfg;tl_boot_config_source source;tl_early_store early;char token[65];br_hmac_key_context hk;br_hmac_context hm;br_sha256_context sha;
  f=fopen(argv[2],"rb");assert(f&&fread(expected,1,108,f)==108);fclose(f);assert(!memcmp(initial,expected,108));
  f=fopen(argv[3],"rb");assert(f&&fread(flash,1,sizeof(flash),f)==sizeof(flash));fclose(f);
  memset(&source,0,sizeof(source));source.storage=&port;memcpy(source.identity,root.identity,32);source.key=tl_slib_config_key;source.key_context=&root;source.page=scratch;
  assert(!tl_boot_config_load(&source,&cfg,id)&&!memcmp(id,root.identity,32));assert(!tl_config_resolve_credential(&cfg,id,tl_slib_credential,&root,token));
  br_hmac_key_init(&hk,&br_sha256_vtable,token,64);br_hmac_init(&hm,&hk,32);
  br_hmac_update(&hm,"Jagonzn/JG-M01/command/v1",sizeof("Jagonzn/JG-M01/command/v1")-1);br_hmac_update(&hm,cfg.project,strlen(cfg.project)+1);br_hmac_update(&hm,cfg.device,strlen(cfg.device)+1);br_hmac_update(&hm,"source-identity/v1",18);br_hmac_out(&hm,digest);
  br_sha256_init(&sha);br_sha256_update(&sha,"TL-EARLY-DOMAIN-v1",18);br_sha256_update(&sha,digest,32);br_sha256_update(&sha,cfg.model,strlen(cfg.model));br_sha256_out(&sha,domain);
  f=fopen(argv[4],"rb");assert(f&&fread(flash,1,sizeof(flash),f)==sizeof(flash));fclose(f);assert(!tl_early_open(&early,&port,domain)&&tl_early_count(&early)==0);
  memcpy(flash,baseline,sizeof(flash));
 }
 assert(!tl_entropy_next(&entropy,root.identity,first));assert(!tl_entropy_next(&entropy,root.identity,next)&&memcmp(first,next,32));
 for(cut=0;cut<=2048;cut++){
  memcpy(flash,baseline,sizeof(flash));memset(counter_words,255,sizeof(counter_words));assert(!tl_seed_store_init(&state,root.identity,&port,&counter,&entropy));budget=cut;
  result=tl_entropy_next(&entropy,root.identity,output);budget=-1;if(result)assert(zero(output));else assert(!memcmp(output,first,32));
  assert(!counter.read(counter.context,&count)&&count==1);
  assert(!tl_seed_store_init(&state,root.identity,&port,&counter,&entropy));assert(!tl_entropy_next(&entropy,root.identity,output)&&!memcmp(output,next,32));
 }
 /* 计数先消耗、半字未完全写完即报错，同一序号绝不再次使用。 */
 memcpy(flash,baseline,sizeof(flash));memset(counter_words,255,sizeof(counter_words));partial=1;
 assert(tl_entropy_next(&entropy,root.identity,output)<0&&zero(output));partial=0;
 assert(!tl_entropy_next(&entropy,root.identity,output)&&!memcmp(output,next,32));
 /* 只回滚密文页，计数器保留：向前恢复，不重新输出旧材料。 */
 memcpy(flash,baseline,sizeof(flash));assert(!tl_entropy_next(&entropy,root.identity,output)&&memcmp(output,first,32)&&memcmp(output,next,32));
 counter_words[10]=0;assert(tl_entropy_next(&entropy,root.identity,output)<0&&zero(output));
 memset(counter_words,0,sizeof(counter_words));assert(counter.burn(counter.context,2048)<0);
 for(i=0;i<32;i++)m.initial_seed[i]=0;
 assert(tl_seed_initial(&m,initial)<0);
 puts("PASS: real AES-GCM seed storage, 2049 cutpoints after monotonic burn, partial counter write, ciphertext rollback recovery, no output on failure, holes/exhaustion refusal");return 0;}
