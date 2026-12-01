#include "jagonzn_time_ch395.h"
#include "time_ch395_mock.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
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
static void setup(tl_long_config *c){size_t n;const unsigned char *g=br_ec_p256_m31.generator(BR_EC_secp256r1,&n);assert(n==65);memset(c,0,sizeof(*c));strcpy(c->hostname,"mqtt.example.test");strcpy(c->project,"project_1");strcpy(c->device,"device_1");strcpy(c->client_id,"client_1");strcpy(c->credential_ref,"slot:fixture");strcpy(c->model,"1.1.0");c->ip[0]=192;c->ip[1]=168;c->ip[2]=1;c->ip[3]=99;c->port=18883;c->time_port=18884;c->dn_size=1;c->ca_dn[0]=48;memcpy(c->ca_point,g,65);memcpy(c->time_point,g,65);}
int main(void){tl_time_ch395 s;tl_long_config c;unsigned char q[80]={1},out[160];unsigned tick=100;int result;const char *h="HTTP/1.1 200 OK\r\nContent-Length: 160\r\n\r\n";setup(&c);memcpy(http,h,strlen(h));memset(http+strlen(h),0x55,160);total=strlen(h)+160;tl_time_ch395_init(&s);
 assert(tl_time_ch395_poll(&s,&c,q,tick,0,out)==-1&&opened==0);
 assert(!tl_time_ch395_poll(&s,&c,q,tick,1,out)&&opened==1);status=8;available=1;
 do{result=tl_time_ch395_poll(&s,&c,q,++tick,1,out);}while(!result);assert(result==1&&s.phase==0&&sent==1&&closed==2&&out[0]==0x55&&out[159]==0x55);
 available=0;position=0;assert(!tl_time_ch395_poll(&s,&c,q,1000,1,out));assert(tl_time_ch395_poll(&s,&c,q,1901,1,out)==-1&&!s.phase);
 assert(!tl_time_ch395_poll(&s,&c,q,2000,1,out));q[0]++;assert(tl_time_ch395_poll(&s,&c,q,2001,1,out)==-1&&!s.phase);
 assert(!tl_time_ch395_poll(&s,&c,q,3000,1,out));status=8;overflow=1;assert(tl_time_ch395_poll(&s,&c,q,3001,1,out)==-1&&!s.phase);overflow=0;
 assert(!tl_time_ch395_poll(&s,&c,q,4000,1,out));status=16;assert(tl_time_ch395_poll(&s,&c,q,4001,1,out)==-1);
 fault=1;assert(tl_time_ch395_poll(&s,&c,q,5000,1,out)==-1);fault=0;phy=0;assert(tl_time_ch395_poll(&s,&c,q,5001,1,out)==-1);
 puts("PASS: CH395 socket1 ownership, real HTTP assembly/fragmentation, timeout, changed challenge, overflow, disconnect and driver/link faults; no socket0 calls");return 0;}
