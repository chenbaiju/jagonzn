#include "jagonzn_signed_time.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void read_exact(const char *path,unsigned char *p,size_t n){FILE *f=fopen(path,"rb");assert(f&&fread(p,1,n,f)==n&&fgetc(f)==EOF);fclose(f);}
int main(int argc,char **argv){unsigned char key[65],request[80],reply[160],generated[80];tl_time_challenge state;uint64_t utc;uint32_t uncertainty;
 assert(argc==4);read_exact(argv[1],key,65);read_exact(argv[2],request,80);read_exact(argv[3],reply,160);memset(&state,0,sizeof(state));
 assert(!tl_time_begin(&state,request+16,request+48,100,1704067200000ULL,generated));assert(!memcmp(generated,request,80));
 assert(!tl_time_accept(&state,key,reply,160,150,&utc,&uncertainty));assert(uncertainty==150&&utc>=1704067200000ULL);
 assert(tl_time_accept(&state,key,reply,160,150,&utc,&uncertainty)<0);
 memset(&state,0,sizeof(state));assert(!tl_time_begin(&state,request+16,request+48,100,1704067200000ULL,generated));reply[159]^=1;
 assert(tl_time_accept(&state,key,reply,160,150,&utc,&uncertainty)<0);
 puts("PASS: live NTS-backed factory signer response accepted by actual firmware verifier; replay and signature mutation rejected");return 0;}
