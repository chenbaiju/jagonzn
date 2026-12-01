#include "jagonzn_long_config.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static int point(const unsigned char *p){return p[0]==4&&p[64]==1;}
int main(void){
 tl_long_config c,v,original;unsigned char wire[768],valid[768];unsigned i;
 memset(&c,0,sizeof(c));strcpy(c.hostname,"mqtt.example.test");strcpy(c.project,"project_1");
 strcpy(c.device,"device_1");strcpy(c.client_id,"client_1");strcpy(c.credential_ref,"slot:test-key");strcpy(c.model,"1.1.0");
 c.ip[0]=192;c.ip[1]=168;c.ip[2]=1;c.ip[3]=99;c.port=18883;c.time_port=18884;c.dn_size=1;c.ca_dn[0]=48;
 c.ca_point[0]=c.time_point[0]=4;c.ca_point[64]=c.time_point[64]=1;
 assert(!tl_long_config_encode(&c,point,wire,sizeof(wire)));memcpy(valid,wire,768);
 assert(!tl_long_config_decode(wire,768,point,&v));assert(!memcmp(&c,&v,sizeof(c)));
 original=v;
 for(i=0;i<768;i++)assert(tl_long_config_decode(valid,i,point,&v)==-1);
 assert(!memcmp(&v,&original,sizeof(v)));
 for(i=10;i<16;i++){memcpy(wire,valid,768);wire[i]=1;assert(tl_long_config_decode(wire,768,point,&v)==-1);}
 memcpy(wire,valid,768);wire[4]=3;assert(tl_long_config_decode(wire,768,point,&v)==-1);
 memcpy(wire,valid,768);memset(wire+276,'a',64);wire[340]=0;assert(tl_long_config_decode(wire,768,point,&v)==-1);
 memcpy(wire,valid,768);wire[378]=wire[379]=0;assert(tl_long_config_decode(wire,768,point,&v)==-1);
 memcpy(wire,valid,768);wire[374]=127;assert(tl_long_config_decode(wire,768,point,&v)==-1);
 memcpy(wire,valid,768);wire[702]=0;assert(tl_long_config_decode(wire,768,point,&v)==-1);
 memcpy(wire,valid,768);wire[767]=0;assert(tl_long_config_decode(wire,768,point,&v)==-1);
 assert(tl_long_config_decode(valid,768,0,&v)==-1);
 strcpy(c.hostname,"-bad.test");assert(tl_long_config_validate(&c,point)==-1);strcpy(c.hostname,"mqtt.example.test");
 strcpy(c.model,"01.1.0");assert(tl_long_config_validate(&c,point)==-1);strcpy(c.model,"65536.1.0");assert(tl_long_config_validate(&c,point)==-1);
 puts("PASS: long configuration roundtrip, all 768 truncations, version/reserved fields, credential reference, endpoint, key-validator and model rejection; failed decode preserves output");return 0;
}
