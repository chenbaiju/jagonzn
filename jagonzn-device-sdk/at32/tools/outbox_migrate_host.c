/* 离线迁移引擎仅修改内存备份；复用固件C存储规则，不连接探针。 */
#include "jagonzn_lock_outbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
static unsigned char image[131072];
static int read_page(void *context,unsigned page,unsigned char out[1024])
{ if(page>1)return -1; memcpy(out,(unsigned char *)context+page*1024,1024);return 0; }
static int erase_page(void *context,unsigned page)
{ if(page>1)return -1;memset((unsigned char *)context+page*1024,255,1024);return 0; }
static int write_page(void *context,unsigned page,unsigned offset,const unsigned char *data,size_t n)
{ if(page>1 || offset>1024 || n>1024-offset)return -1;memcpy((unsigned char *)context+page*1024+offset,data,n);return 0; }
int main(int argc,char **argv)
{
    tl_lock_outbox q;tl_journal_storage storage={read_page,erase_page,write_page,NULL,image+0x1f000};
    FILE *file;char *end;unsigned long generation;
    if(argc!=5)return 2;
    errno=0;generation=strtoul(argv[4],&end,10);
    if(errno || !*argv[4] || *end || !generation || generation>0xfffffffful)return 2;
    file=fopen(argv[1],"rb");if(!file)return 3;
    if(fread(image,1,sizeof(image),file)!=sizeof(image) || fgetc(file)!=EOF){fclose(file);return 3;}
    if(fclose(file))return 3;
    if(tl_lock_outbox_open(&q,&storage) || tl_lock_outbox_migrate_model(&q,argv[3],(uint32_t)generation))return 4;
    file=fopen(argv[2],"wb");if(!file)return 5;
    if(fwrite(image,1,sizeof(image),file)!=sizeof(image)){fclose(file);return 5;}
    if(fclose(file))return 5;
    printf("{\"generation\":%lu,\"sourceCount\":%u,\"format\":5,\"flashExecuted\":false}\n",(unsigned long)q.generation,q.count);
    return 0;
}
