#include "jagonzn_startup_session.h"
#include "time_ch395_mock.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char fixture_key[65];
static unsigned status,opened,closed,sent,position,available,overflow,fault,phy=1;static unsigned char http[512];static size_t total;
static void socket1(unsigned s){assert(s==1);}
void tl_port_watchdog(void){}unsigned tl_port_network_fault(void){return fault;}unsigned CH395CMDGetPHYStatus(void){return phy;}
void CH395CloseSocket(unsigned s){socket1(s);closed++;}unsigned CH395GetSocketInt(unsigned s){unsigned v=status;socket1(s);status=0;return v;}
void CH395SetSocketDesIP(unsigned s,unsigned char *p){socket1(s);assert(p[0]==192);}void CH395SetSocketDesPort(unsigned s,unsigned p){socket1(s);assert(p==18884);}
void CH395SetSocketSourPort(unsigned s,unsigned p){socket1(s);assert(p>=49152);}void CH395SetSocketProtType(unsigned s,unsigned p){socket1(s);assert(p==PROTO_TYPE_TCP);}
void CH395SetSocketRecvBuf(unsigned s,unsigned start,unsigned size){socket1(s);assert(start==0&&size==8);}void CH395SetSocketSendBuf(unsigned s,unsigned start,unsigned size){socket1(s);assert(start==8&&size==8);}
unsigned CH395OpenSocket(unsigned s){socket1(s);opened++;return 0;}unsigned CH395TCPConnect(unsigned s){socket1(s);return 0;}
void CH395SendData(unsigned s,unsigned char *p,UINT16 n){socket1(s);assert(n>80&&!memcmp(p,"POST /device/bootstrap/time",26));sent++;}
unsigned CH395GetRecvLength(unsigned s){socket1(s);if(overflow)return 513;return available&&position<total?1:0;}
void CH395GetRecvData(unsigned s,UINT16 n,unsigned char *p){socket1(s);assert(n==1);*p=http[position++];}
static void setup(tl_long_config *c){size_t n;const unsigned char *g=fixture_key;n=65;assert(n==65);memset(c,0,sizeof(*c));strcpy(c->hostname,"mqtt.example.test");strcpy(c->project,"project_1");strcpy(c->device,"device_1");strcpy(c->client_id,"client_1");strcpy(c->credential_ref,"slot:fixture");strcpy(c->model,"1.1.0");c->ip[0]=192;c->ip[1]=168;c->ip[2]=1;c->ip[3]=99;c->port=18883;c->time_port=18884;c->dn_size=1;c->ca_dn[0]=48;memcpy(c->ca_point,g,65);memcpy(c->time_point,g,65);}
static unsigned char flash[2][1024],page[1024],envelope[836],seed[32];static unsigned collects,publishes,clock_tick,credential_delay,entropy_delay,published_tick;
static int storage_read(void *p,unsigned slot,unsigned off,void *out,size_t n){(void)p;assert(slot<2&&off+n<=1024);memcpy(out,flash[slot]+off,n);return 0;}
static int storage_erase(void *p,unsigned slot){(void)p;assert(slot<2);memset(flash[slot],255,1024);return 0;}
static int storage_write(void *p,unsigned slot,unsigned off,const void *data,size_t n){size_t i;const unsigned char *b=data;(void)p;assert(slot<2&&off+n<=1024);for(i=0;i<n;i++){assert((flash[slot][off+i]&b[i])==b[i]);flash[slot][off+i]&=b[i];}return 0;}
static int config_key(void *p,const unsigned char *id,unsigned char *out){(void)p;assert(id[0]==1);memset(out,0x33,32);return 0;}
static int seed_read(void *p,unsigned char *out){(void)p;memcpy(out,seed,32);return 0;}
static int seed_advance(void *p,const unsigned char *old,const unsigned char *next){(void)p;assert(!memcmp(old,seed,32));memcpy(seed,next,32);clock_tick+=entropy_delay;return 0;}
static void collect_app(void *p){(void)p;collects++;}
static uint32_t current_tick(void *p){(void)p;return clock_tick;}
static int yes(void *p){(void)p;return 1;}
static int credential(void *p,const char *ref,tl_credential_record *out){(void)p;clock_tick+=credential_delay;memset(out,0,sizeof(*out));out->identity[0]=1;strcpy(out->reference,ref);memset(out->token,'a',64);return 0;}
static int publish(void *p,const tl_long_config *c,tl_test_config *out,uint32_t tick){(void)p;(void)c;published_tick=tick;assert(out->ready==0&&out->version==2&&out->token[0]=='a');assert(out->utc==1792650000);out->ready=TL_TEST_CONFIG_READY;publishes++;return 0;}
static void file(const char *name,void *out,size_t n){FILE *f=fopen(name,"rb");assert(f&&fread(out,1,n,f)==n);assert(fgetc(f)==EOF);fclose(f);}
int main(int argc,char **argv){tl_startup_session session;tl_test_config prepared;tl_long_config c;tl_config_storage storage={0,storage_read,storage_erase,storage_write};tl_boot_config_source source;tl_entropy_storage entropy={0,seed_read,seed_advance};tl_startup_application app={0,collect_app,yes,yes,current_tick,credential,publish};unsigned char nonce[12]={1};unsigned tick=100;int result;const char *header="HTTP/1.1 200 OK\r\nContent-Length: 160\r\n\r\n";
 assert(argc==3);file(argv[1],fixture_key,65);setup(&c);memset(&source,0,sizeof(source));source.storage=&storage;source.identity[0]=1;source.key=config_key;source.page=page;source.envelope=envelope;memset(flash,255,sizeof(flash));assert(!tl_boot_config_save(&source,&c,nonce));
 memcpy(http,header,strlen(header));file(argv[2],http+strlen(header),160);total=strlen(header)+160;memset(seed,0xa5,32);
 clock_tick=tick;credential_delay=20;entropy_delay=10;
 assert(!tl_startup_init(&session,&source,&entropy,&app,&prepared,1704067200000ULL));assert(tl_startup_poll(&session,tick)==0);status=8;available=1;
 do{result=(clock_tick=++tick,tl_startup_poll(&session,tick));}while(!result);assert(result==1&&session.boot.phase==4&&publishes==1&&prepared.ready==TL_TEST_CONFIG_READY&&!session.time.phase);assert(collects>100);assert(published_tick==tick+30);assert(prepared.utc_millis>=30);assert(tl_startup_poll(&session,++tick)==1&&publishes==1);
 /* 慢凭据读取消耗时间预算，不能用旧poll时刻绕过。 */
 memset(seed,0xa5,32);position=0;credential_delay=1000;entropy_delay=0;clock_tick=tick=100;
 assert(!tl_startup_init(&session,&source,&entropy,&app,&prepared,1704067200000ULL));assert(tl_startup_poll(&session,tick)==0);status=8;
 do{clock_tick=++tick;result=tl_startup_poll(&session,tick);}while(!result);
 assert(result==-1&&session.boot.phase==5&&publishes==1&&prepared.ready==0&&!session.time.phase);
 credential_delay=0;
 memset(seed,0xa5,32);available=0;position=0;assert(!tl_startup_init(&session,&source,&entropy,&app,&prepared,1704067200000ULL));assert(tl_startup_poll(&session,100)==0&&session.time.phase==1);assert(tl_startup_poll(&session,1001)==-1&&session.boot.phase==5&&!session.time.phase);assert(tl_startup_poll(&session,3999)==0&&session.boot.phase==5);
 puts("PASS: encrypted persisted configuration -> ratcheted challenge -> CH395 HTTP -> real server signature -> credential -> fresh 700-byte client handoff; timeout closes socket1 and preserves retry delay");return 0;}
