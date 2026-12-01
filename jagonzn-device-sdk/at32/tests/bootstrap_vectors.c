#include "jagonzn_bootstrap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char key[65],response[160];static unsigned collected,ready_count;static int mode;
static void collect(void *p){(void)p;collected++;}
static int load(void *p,tl_long_config *c,unsigned char *id){(void)p;if(mode==1)return -1;memset(c,0,sizeof(*c));memset(id,0,32);id[0]=1;strcpy(c->hostname,"mqtt.example.test");strcpy(c->project,"project_1");strcpy(c->device,"device_1");strcpy(c->client_id,"client_1");strcpy(c->credential_ref,"slot:fixture");strcpy(c->model,"1.1.0");c->ip[0]=192;c->ip[1]=168;c->ip[2]=1;c->ip[3]=99;c->port=18883;c->time_port=18884;c->dn_size=1;c->ca_dn[0]=48;memcpy(c->ca_point,key,65);memcpy(c->time_point,key,65);return 0;}
static int entropy(void *p,unsigned char *v){(void)p;memset(v,0,32);if(mode==2)return -1;v[0]=2;return 0;}
static int net(void *p){(void)p;return mode==3?0:1;}
static int exchange(void *p,const unsigned char *q,unsigned char *v){(void)p;(void)q;if(mode==4)return 0;memcpy(v,response,160);if(mode==5)v[100]^=1;return 1;}
static int credential(void *p,const char *ref,tl_credential_record *v){(void)p;if(mode==6)return -1;memset(v,0,sizeof(*v));v->identity[0]=1;strcpy(v->reference,ref);memset(v->token,'a',64);return 0;}
static int ready(void *p,const tl_long_config *c,const char *token,uint64_t utc,uint32_t tick,uint32_t uncertainty){(void)p;(void)c;(void)tick;assert(utc==1792650000000ULL&&uncertainty==100&&token[0]=='a');ready_count++;return mode==7?-1:0;}
static void readfile(const char *name,void *out,size_t n){FILE *f=fopen(name,"rb");assert(f&&fread(out,1,n,f)==n);assert(fgetc(f)==EOF);fclose(f);}
int main(int argc,char **argv){tl_bootstrap state;tl_boot_ports ports={0,collect,load,entropy,net,exchange,credential,ready};unsigned m;assert(argc==3);readfile(argv[1],key,65);readfile(argv[2],response,160);
 assert(!tl_boot_init(&state,1704067200000ULL));assert(tl_boot_poll(&state,&ports,100)==1&&state.phase==4&&ready_count==1);assert(tl_boot_poll(&state,&ports,200)==1&&ready_count==1);
 for(m=1;m<=7;m++){unsigned before=collected;mode=(int)m;assert(!tl_boot_init(&state,1704067200000ULL));assert(tl_boot_poll(&state,&ports,100)!=1);assert(collected==before+1);if(m==3)assert(state.phase==1);else if(m==4){assert(state.phase==2);assert(tl_boot_poll(&state,&ports,1001)==-1&&state.phase==5);}else assert(state.phase==5);assert(tl_boot_poll(&state,&ports,1002)!=1);}
 puts("PASS: Python service signature accepted by real C verifier; startup handoff once, configuration/entropy/network/signature/credential/handoff failures, bounded timeouts/backoff and continued collection");return 0;}
