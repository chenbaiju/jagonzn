#include "jagonzn_slib_material.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char image[288];static unsigned uob,status,range,reads;
unsigned tl_slib_test_uob(void){return uob;}unsigned tl_slib_test_status(void){return status;}unsigned tl_slib_test_range(void){return range;}
int tl_slib_test_read(unsigned char *p,unsigned n){assert(n==288);memcpy(p,image,n);reads++;return 0;}
static int zero(const void *p,unsigned n){const unsigned char *b=p;while(n--)if(*b++)return 0;return 1;}
int main(int argc,char **argv){tl_slib_material out;tl_slib_context context;tl_credential_record credential;unsigned char key[32];unsigned char id[32];unsigned i;FILE *f;
 assert(argc==2);f=fopen(argv[1],"rb");assert(f&&fread(image,1,288,f)==288);fclose(f);memcpy(id,image+8,32);
 memset(&out,0xaa,sizeof(out));assert(tl_slib_material_read(id,&out)<0&&zero(&out,sizeof(out))&&!reads);
 uob=2;assert(tl_slib_material_read(id,&out)<0&&!reads);status=8;range=115|(116<<11)|(117<<22);assert(tl_slib_material_read(id,&out)<0&&!reads);
 range=115|(116<<11)|(116<<22);assert(!tl_slib_material_read(id,&out)&&reads==1);assert(!memcmp(out.config_key,image+40,32)&&!memcmp(out.initial_seed,image+72,32)&&!memcmp(out.credential.token,image+169,65));
 memcpy(context.identity,id,32);assert(!tl_slib_config_key(&context,id,key)&&!memcmp(key,image+40,32));
 assert(!tl_slib_credential(&context,"slot:fixture",&credential)&&!memcmp(credential.token,image+169,65));
 assert(tl_slib_credential(&context,"slot:wrong",&credential)<0&&zero(&credential,sizeof(credential)));
 uob=0;assert(tl_slib_config_key(&context,id,key)<0&&zero(key,32));uob=2;
 for(i=0;i<288;i++){image[i]^=1;assert(tl_slib_material_read(id,&out)<0&&zero(&out,sizeof(out)));image[i]^=1;}
 id[0]^=1;assert(tl_slib_material_read(id,&out)<0&&zero(&out,sizeof(out)));
 puts("PASS: actual sLib gate branch, no material read before RDP/range, canonical profile identity/CRC and 288 mutations, secrets cleared on failure");return 0;}
