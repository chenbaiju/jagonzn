#include "jagonzn_early_import.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
static unsigned char flash[4][2][1024],baseline[4][2][1024];static int budget[4]={-1,-1,-1,-1};
static unsigned bankno(void *c){return (unsigned)(uintptr_t)c;}
static int step(unsigned b){if(!budget[b])return -1;if(budget[b]>0)--budget[b];return 0;}
static int rd(void *c,unsigned p,unsigned o,void *out,size_t n){unsigned b=bankno(c);assert(b<4&&p<2&&o+n<=1024);memcpy(out,flash[b][p]+o,n);return 0;}
static int er(void *c,unsigned p){unsigned b=bankno(c),i;for(i=0;i<1024;i++){if(step(b))return -1;flash[b][p][i]=255;}return 0;}
static int wr(void *c,unsigned p,unsigned o,const void *in,size_t n){unsigned b=bankno(c);const unsigned char *bytes=in;size_t i;for(i=0;i<n;i++){if(step(b))return -1;assert((flash[b][p][o+i]&bytes[i])==bytes[i]);flash[b][p][o+i]&=bytes[i];}return 0;}
static int jr(void *c,unsigned p,unsigned char *out){return rd(c,p,0,out,1024);}
static int jw(void *c,unsigned p,unsigned o,const unsigned char *bytes,size_t n){return wr(c,p,o,bytes,n);}
static tl_journal_storage storage(unsigned b){tl_journal_storage s={jr,er,jw,0,(void *)(uintptr_t)b};return s;}
static void openq(tl_lock_outbox *q){tl_journal_storage main=storage(1),archive=storage(2),overflow=storage(3);assert(!tl_lock_outbox_open(q,&main));assert(!tl_lock_outbox_reserves(q,&archive,&overflow));}
int main(void){tl_early_store early;tl_early_record record;tl_lock_outbox q,archive;tl_outbox_entry changed;tl_config_storage port={0,rd,er,wr};tl_journal_storage s;unsigned char identity[32]={1},domain[32],raw[16]={0},ids[64];int cut,r;
 memset(flash,255,sizeof(flash));
 for(cut=1;cut<4;cut++){s=storage((unsigned)cut);assert(!tl_lock_outbox_open(&q,&s));assert(!tl_lock_outbox_model(&q,"1.1.0"));assert(!tl_lock_outbox_identity(&q,identity));}
 openq(&q);assert(!tl_early_domain(&q,domain));assert(!tl_early_open(&early,&port,domain));assert(tl_early_push(&early,raw,0,4)==1);
 assert(tl_early_bind_import(&early,1,1792650000123ULL)==1);memcpy(baseline,flash,sizeof(flash));
 for(cut=0;cut<=2048;cut++){
  memcpy(flash,baseline,sizeof(flash));assert(!tl_early_open(&early,&port,domain));openq(&q);budget[2]=cut;
  r=tl_early_import_one(&early,&q,1792650999999ULL);budget[2]=-1;
  assert(!tl_early_open(&early,&port,domain));openq(&q);
  if(tl_early_count(&early))assert(tl_early_import_one(&early,&q,1792651999999ULL)==1);
  assert(!tl_early_count(&early));s=storage(2);assert(!tl_lock_outbox_open(&archive,&s)&&archive.count==1);
  assert(!memcmp(archive.entries[0].raw,raw,16));assert(archive.entries[0].flags==16);
  if(!cut)memcpy(ids,archive.entries[0].source_id,64);else assert(!memcmp(ids,archive.entries[0].source_id,64));
  (void)r;
 }
 /* 下游提交成功、本地确认失败：重启后ID及消息ID完全不变。 */
 memcpy(flash,baseline,sizeof(flash));assert(!tl_early_open(&early,&port,domain));openq(&q);budget[0]=0;
 assert(tl_early_import_one(&early,&q,1792650000123ULL)<0);budget[0]=-1;
 assert(!tl_early_open(&early,&port,domain));assert(tl_early_peek(&early,&record)==1&&record.import_ms==1792650000123ULL);
 openq(&q);assert(tl_early_import_one(&early,&q,1792652999999ULL)==1);
 s=storage(2);assert(!tl_lock_outbox_open(&archive,&s)&&archive.count==1&&!memcmp(ids,archive.entries[0].source_id,64));
 /* 同一来源不同消息ID拒绝，保持原件。 */
 changed=archive.entries[0];changed.message_ids[0][15]^=1;
 assert(tl_lock_outbox_import_early(&q,&changed)==TL_LOCK_CONFLICT);
 /* 所有本地删除中断边界：真实下游始终只有一个来源。 */
 for(cut=0;cut<=2048;cut++){
  memcpy(flash,baseline,sizeof(flash));assert(!tl_early_open(&early,&port,domain));openq(&q);budget[0]=cut;
  (void)tl_early_import_one(&early,&q,1792650000123ULL);budget[0]=-1;
  assert(!tl_early_open(&early,&port,domain));openq(&q);
  if(tl_early_count(&early))assert(tl_early_import_one(&early,&q,1792653999999ULL)==1);
  s=storage(2);assert(!tl_lock_outbox_open(&archive,&s)&&archive.count==1&&!memcmp(ids,archive.entries[0].source_id,64));
 }
 /* 不同序号即使原字节相同也保留独立身份，直到隔离区满则背压不删来源。 */
 for(cut=1;cut<TL_OUTBOX_LIMIT;cut++){assert(tl_early_push(&early,raw,0,4)==1);assert(tl_early_import_one(&early,&q,1792650000123ULL)==1);}
 s=storage(2);assert(!tl_lock_outbox_open(&archive,&s)&&archive.count==TL_OUTBOX_LIMIT);
 assert(tl_early_push(&early,raw,0,4)==1);assert(tl_early_import_one(&early,&q,1792650000123ULL)<0&&tl_early_count(&early)==1);
 /* 错身份拒绝且不删除早期来源。 */
 early.identity[0]^=1;assert(tl_early_import_one(&early,&q,1792650000123ULL)<0&&tl_early_count(&early)==1);
 puts("PASS: real outbox import, 4098 target/source-write interruption cases, original bytes and frozen IDs, downstream-committed/source-unconfirmed reboot, identity refusal");return 0;
}
