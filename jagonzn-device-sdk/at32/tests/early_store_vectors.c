#include "jagonzn_early_store.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char flash[2][1024], saved[2][1024], id[32];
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
static uint64_t sink_sequence;static unsigned deliveries;static int sink_mode;
static int sink(void *context,const unsigned char identity[32],const tl_early_record *record){
 (void)context;assert(identity[0]==9);assert(record->sequence);
 if(sink_mode)return sink_mode;
 if(sink_sequence!=record->sequence){sink_sequence=record->sequence;deliveries++;}
 return 1;
}
int main(void){tl_config_storage port={0,rd,erase,program};tl_early_store q;tl_early_record record;tl_uart_frame frame;unsigned char raw[16]={0};int cut,r;unsigned i;
 memset(flash,255,sizeof(flash));id[0]=9;assert(!tl_early_open(&q,&port,id));assert(tl_early_count(&q)==0);
 assert(tl_early_push(&q,raw,0,4)==1);assert(tl_early_peek(&q,&record)==1&&record.sequence==1&&record.valid==0&&record.sensor==4);
 memset(&frame,0,sizeof(frame));frame.command=0xa2;frame.size=1;
 assert(tl_early_frame(&q,&frame,1,0)==0&&tl_early_count(&q)==1);
 frame.command=1;frame.size=22;frame.payload[9]=0x18;
 assert(tl_early_frame(&q,&frame,1,0)==1&&tl_early_count(&q)==2);
 assert(tl_early_confirm(&q,1)==1);assert(tl_early_confirm(&q,2)==1);
 assert(tl_early_push(&q,raw,0,4)==1);
 /* 使用独立基线，验证未知UTC的防拆已先保存。 */
 memset(flash,255,sizeof(flash));assert(!tl_early_open(&q,&port,id));assert(tl_early_push(&q,raw,0,4)==1);
 memcpy(saved,flash,sizeof(flash));
 for(cut=0;cut<=2048;cut++){
  memcpy(flash,saved,sizeof(flash));budget=-1;assert(!tl_early_open(&q,&port,id));budget=cut;
  r=tl_early_push(&q,raw,0,4);budget=-1;assert(!tl_early_open(&q,&port,id));
  assert(tl_early_count(&q)==1||tl_early_count(&q)==2);if(r==1)assert(tl_early_count(&q)==2);
  assert(tl_early_peek(&q,&record)==1&&record.sequence==1);
 }
 for(cut=0;cut<=2048;cut++){
  memcpy(flash,saved,sizeof(flash));budget=-1;assert(!tl_early_open(&q,&port,id));budget=cut;
  r=tl_early_confirm(&q,1);budget=-1;assert(!tl_early_open(&q,&port,id));
  assert(tl_early_count(&q)<=1);if(r==1)assert(tl_early_count(&q)==0);
  if(tl_early_count(&q))assert(tl_early_peek(&q,&record)==1&&record.sequence==1);
 }
 memcpy(flash,saved,sizeof(flash));assert(!tl_early_open(&q,&port,id));assert(tl_early_confirm(&q,2)<0);
 assert(tl_early_confirm(&q,1)==1);assert(!tl_early_open(&q,&port,id));assert(tl_early_push(&q,raw,0,4)==1);
 assert(tl_early_peek(&q,&record)==1&&record.sequence==2);
 for(i=1;i<TL_EARLY_LIMIT;i++)assert(tl_early_push(&q,raw,0,4)==1);
 memcpy(saved,flash,sizeof(flash));assert(tl_early_push(&q,raw,0,4)==TL_EARLY_FULL);assert(!memcmp(saved,flash,sizeof(flash)));
 assert(!tl_early_open(&q,&port,id)&&tl_early_count(&q)==TL_EARLY_LIMIT);
 raw[15]=1;assert(tl_early_push(&q,raw,0,4)<0);raw[15]=0;
 /* 下游已提交但本地确认断电，重启重复交付必须是同一身份和序号。 */
 sink_mode=-1;assert(tl_early_drain_one(&q,sink,0)<0&&tl_early_count(&q)==TL_EARLY_LIMIT);
 sink_mode=0;budget=0;assert(tl_early_drain_one(&q,sink,0)<0);budget=-1;
 assert(deliveries==1);assert(!tl_early_open(&q,&port,id));assert(tl_early_drain_one(&q,sink,0)==1&&deliveries==1);
 memcpy(saved,flash,sizeof(flash));
 id[0]=10;assert(tl_early_open(&q,&port,id)<0);assert(!memcmp(saved,flash,sizeof(flash)));
 puts("PASS: early source FIFO, 4098 interruption cases, stable sequence after reboot and confirmation, full refusal, raw CRC and identity separation");return 0;
}
