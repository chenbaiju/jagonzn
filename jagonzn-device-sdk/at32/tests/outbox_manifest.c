/* PC来源清单使用与固件相同的持久页解析/JSON转换，不另造协议编码。 */
#include "jagonzn_lock_outbox.h"
#include <stdio.h>
#include <string.h>
static unsigned char pages[2048];
static int read_page(void *unused,unsigned page,unsigned char out[1024])
{ (void)unused; if(page>1) return -1; memcpy(out,pages+page*1024,1024); return 0; }
static int erase_page(void *unused,unsigned page) { (void)unused; (void)page; return -1; }
static int write_page(void *unused,unsigned page,unsigned offset,const unsigned char *data,size_t size)
{ (void)unused; (void)page; (void)offset; (void)data; (void)size; return -1; }
static void print_id(const unsigned char id[16])
{
    unsigned i; for(i=0;i<16;++i) { if(i==4 || i==6 || i==8 || i==10) putchar('-'); printf("%02x",id[i]); }
}
int main(int argc,char **argv)
{
    tl_lock_outbox outbox;
    tl_lock_batch batch;
    tl_journal_storage storage={read_page,erase_page,write_page,NULL,NULL};
    FILE *input; unsigned i,j; int result;
    if(argc!=2 || !(input=fopen(argv[1],"rb"))) return 1;
    result=fread(pages,1,sizeof(pages),input)==sizeof(pages) && fgetc(input)==EOF;
    fclose(input); if(!result || tl_lock_outbox_open(&outbox,&storage)) return 2;
    printf("{\"generation\":%lu,\"sources\":[",(unsigned long)outbox.generation);
    for(i=0;i<outbox.count;++i) {
        result=tl_lock_outbox_source_batch(&outbox,i,&batch);
        printf("%s{\"sourceRecordId\":\"",i ? "," : ""); print_id(outbox.entries[i].source_id);
        printf("\",\"convertResult\":%d,\"messages\":[",result);
        for(j=0;result>0 && j<batch.count;++j)
            printf("%s{\"kind\":%u,\"body\":%s}",j ? "," : "",batch.messages[j].kind,batch.messages[j].json);
        printf("]}");
    }
    puts("]}"); return 0;
}
