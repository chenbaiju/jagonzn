#include "jagonzn_boot_client.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void){tl_long_config c;tl_test_config out,previous;char token[65];unsigned char entropy[32]={3};size_t n;const unsigned char *g=br_ec_p256_m31.generator(BR_EC_secp256r1,&n);assert(n==65);
 memset(&c,0,sizeof(c));strcpy(c.hostname,"mqtt.example.test");strcpy(c.project,"project_1");strcpy(c.device,"device_1");strcpy(c.client_id,"client_1");strcpy(c.credential_ref,"slot:fixture");strcpy(c.model,"1.1.0");c.ip[0]=192;c.ip[1]=168;c.ip[2]=1;c.ip[3]=99;c.port=18883;c.time_port=18884;c.dn_size=1;c.ca_dn[0]=48;memcpy(c.ca_point,g,65);memcpy(c.time_point,g,65);memset(token,'a',64);token[64]=0;
 assert(!tl_boot_client_prepare(&c,token,entropy,1792650000000ULL,100,350,100,&out));assert(sizeof(out)==700&&out.ready==0&&out.version==2&&out.utc==1792650000&&out.utc_millis==250&&out.port==18883);assert(!strcmp(out.token,token));previous=out;
 assert(tl_boot_client_prepare(&c,token,entropy,1792650000000ULL,100,1001,100,&out)==-1&&!memcmp(&out,&previous,700));
 assert(!tl_boot_client_prepare(&c,token,entropy,1792650000000ULL,0xfffffff0u,0x10,100,&out)&&out.utc_millis==32);
 token[0]='g';assert(tl_boot_client_prepare(&c,token,entropy,1792650000000ULL,100,200,100,&out)==-1);token[0]='a';memset(entropy,0,32);assert(tl_boot_client_prepare(&c,token,entropy,1792650000000ULL,100,200,100,&out)==-1);
 puts("PASS: real configuration to 700-byte client adapter; fresh compensated time, wrap, stale anchor and invalid token/entropy rejection; ready remains unpublished");return 0;}
