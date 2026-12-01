/* PC离线页计划引擎：复用实物C读写/CRC规则，仅变更指定未知OPEN及计数基线。 */
#include "jagonzn_lock_outbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
static unsigned char image[131072];
static int read_page(void *context,unsigned page,unsigned char out[1024])
{ if(page>1) return -1; memcpy(out,(unsigned char *)context+page*1024,1024); return 0; }
static int erase_page(void *context,unsigned page)
{ if(page>1) return -1; memset((unsigned char *)context+page*1024,255,1024); return 0; }
static int write_page(void *context,unsigned page,unsigned offset,const unsigned char *data,size_t n)
{ if(page>1 || offset>1024 || n>1024-offset) return -1; memcpy((unsigned char *)context+page*1024+offset,data,n); return 0; }
static int forbidden_digest(void *context,const unsigned char *p,size_t n,unsigned char out[32])
{ (void)context;(void)p;(void)n;(void)out;return -1; }
static int number(const char *p,uint32_t *out)
{ char *end; unsigned long long n; errno=0;n=strtoull(p,&end,10);if(errno || !*p || *end || n>0xffffffffu)return -1;*out=(uint32_t)n;return 0; }
int main(int argc,char **argv)
{
    tl_lock_journal j;tl_lock_outbox q;tl_journal_storage js,qs;
    unsigned char id[16];unsigned i,old_count;uint32_t count,utc;uint64_t issued;
    FILE *f;
    if(argc!=6 || tl_lock_command_time(argv[3],&issued) || number(argv[4],&count) || number(argv[5],&utc)) return 2;
    for(i=0;i<16;++i) {
        unsigned v;const char *p=argv[3]+i*2+(i>=4)+(i>=6)+(i>=8)+(i>=10);
        if(sscanf(p,"%2x",&v)!=1)return 2;
        id[i]=(unsigned char)v;
    }
    f=fopen(argv[1],"rb");if(!f)return 3;
    if(fread(image,1,sizeof(image),f)!=sizeof(image) || fgetc(f)!=EOF){fclose(f);return 3;}fclose(f);
    js=(tl_journal_storage){read_page,erase_page,write_page,forbidden_digest,image+0x1f800};
    qs=(tl_journal_storage){read_page,erase_page,write_page,NULL,image+0x1f000};
    if(tl_lock_journal_open(&j,&js) || tl_lock_outbox_open(&q,&qs))return 4;
    /* 该维护合同仅审查过v3；通用解析器升级不扩大此工具的写入资格。 */
    { const unsigned char *format=image+0x1f000+q.active_page*1024+36;
      if(format[0]!=3 || format[1] || format[2] || format[3])return 4; }
    for(i=0;i<j.count;++i)if(!memcmp(j.entries[i].id,id,16))break;
    if(i==j.count || j.entries[i].operation!=TL_CTL_OPEN || j.entries[i].state!=TL_CTL_UNKNOWN)return 5;
    old_count=q.unlock_count;
    if(tl_lock_outbox_reconcile_count(&q,count,utc) || tl_lock_journal_reconcile_open(&j,id,count))return 6;
    f=fopen(argv[2],"wb");if(!f)return 7;
    if(fwrite(image,1,sizeof(image),f)!=sizeof(image)){fclose(f);return 7;}if(fclose(f))return 7;
    printf("{\"sourceCount\":%u,\"oldCount\":%u,\"observedCount\":%u,\"journalGeneration\":%u,\"state\":5,\"successFabricated\":false}\n",q.count,old_count,count,j.generation);
    return 0;
}
