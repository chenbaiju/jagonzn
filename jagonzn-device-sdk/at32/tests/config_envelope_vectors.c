#include "jagonzn_config_envelope.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void){tl_long_config c,out,sentinel;unsigned char id[32]={1},key[32],nonce[12]={2},wire[836],bad[836];size_t n;unsigned i;const unsigned char *g=br_ec_p256_m31.generator(BR_EC_secp256r1,&n);assert(n==65);memset(key,0xa5,32);memset(&c,0,sizeof(c));strcpy(c.hostname,"mqtt.example.test");strcpy(c.project,"project_1");strcpy(c.device,"device_1");strcpy(c.client_id,"client_1");strcpy(c.credential_ref,"slot:fixture");strcpy(c.model,"1.1.0");c.ip[0]=192;c.ip[1]=168;c.ip[2]=1;c.ip[3]=99;c.port=18883;c.time_port=18884;c.dn_size=1;c.ca_dn[0]=48;memcpy(c.ca_point,g,65);memcpy(c.time_point,g,65);
 assert(!tl_config_seal(&c,id,key,nonce,wire));assert(!tl_config_open(wire,836,id,key,&out));assert(!memcmp(&c,&out,sizeof(c)));sentinel=out;
 for(i=0;i<836;i++){memcpy(bad,wire,836);bad[i]^=1;assert(tl_config_open(bad,836,id,key,&out)==-1);assert(!memcmp(&out,&sentinel,sizeof(out)));}
 for(i=0;i<836;i++)assert(tl_config_open(wire,i,id,key,&out)==-1);
 key[0]^=1;assert(tl_config_open(wire,836,id,key,&out)==-1);key[0]^=1;id[0]^=1;assert(tl_config_open(wire,836,id,key,&out)==-1);id[0]^=1;
 memset(nonce,0,12);assert(tl_config_seal(&c,id,key,nonce,wire)==-1);
 puts("PASS: real AES-256-GCM roundtrip, all 836 byte-tampering positions and truncations, wrong key/identity, no unauthenticated output and zero nonce refusal");return 0;}
