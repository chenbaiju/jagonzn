#include "jagonzn_config_security.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char id[32]={1};static unsigned calls;
static int lookup(void *ctx,const char *ref,tl_credential_record *r) {
 unsigned mode=*(unsigned *)ctx;calls++;memcpy(r->identity,id,32);strcpy(r->reference,ref);
 memset(r->token,'a',64);r->token[64]=0;
 if(mode==1)return -1;
 if(mode==2)r->identity[0]^=1;
 if(mode==3)r->reference[5]='X';
 if(mode==4)r->token[0]='g';
 if(mode==5)r->token[64]='x';
 if(mode==6)r->token[0]=0;
 return 0;
}
int main(void) {
 tl_long_config c;unsigned char bad[65];char token[65];size_t n;unsigned mode,i;const unsigned char *g=br_ec_p256_m31.generator(BR_EC_secp256r1,&n);
 assert(n==65&&tl_config_p256_point(g));memset(bad,0,65);bad[0]=4;assert(!tl_config_p256_point(bad));
 memset(bad,255,65);bad[0]=4;assert(!tl_config_p256_point(bad));memcpy(bad,g,65);bad[64]^=1;assert(!tl_config_p256_point(bad));bad[0]=2;assert(!tl_config_p256_point(bad));assert(!tl_config_p256_point(0));
 memset(&c,0,sizeof(c));strcpy(c.hostname,"mqtt.example.test");strcpy(c.project,"project_1");strcpy(c.device,"device_1");strcpy(c.client_id,"client_1");strcpy(c.credential_ref,"slot:fixture");strcpy(c.model,"1.1.0");c.ip[0]=192;c.ip[1]=168;c.ip[2]=1;c.ip[3]=99;c.port=18883;c.time_port=18884;c.dn_size=1;c.ca_dn[0]=48;memcpy(c.ca_point,g,65);memcpy(c.time_point,g,65);
 assert(!tl_long_config_validate(&c,tl_config_p256_point));mode=0;assert(!tl_config_resolve_credential(&c,id,lookup,&mode,token));assert(token[0]=='a'&&token[64]==0);
 for(mode=1;mode<=6;mode++){memset(token,'z',65);assert(tl_config_resolve_credential(&c,id,lookup,&mode,token)==-1);for(i=0;i<65;i++)assert(token[i]==0);}
 assert(tl_config_resolve_credential(&c,id,0,0,token)==-1);
 calls=0;c.ca_point[0]=2;assert(tl_config_resolve_credential(&c,id,lookup,&mode,token)==-1&&calls==0);
 puts("PASS: real BearSSL P-256 generator/invalid points; credential success, missing, identity/reference mismatch, malformed/unterminated token, output clearing and invalid-config preflight");return 0;
}
