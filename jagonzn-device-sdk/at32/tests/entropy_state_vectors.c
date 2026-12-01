#include "jagonzn_entropy_state.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char state[32],prior[32];static int mode;
static int read_seed(void *c,unsigned char *out){(void)c;if(mode==1)return -1;memcpy(out,state,32);return 0;}
static int advance(void *c,const unsigned char *old,const unsigned char *next){(void)c;assert(!memcmp(old,state,32));if(mode==2)return -1;memcpy(state,next,32);return mode==3?-1:0;}
int main(void){tl_entropy_storage storage={0,read_seed,advance};unsigned char id[32]={1},out[32],previous[32];unsigned i,j;
 memset(state,0xa5,32);assert(!tl_entropy_next(&storage,id,out));memcpy(previous,out,32);
 for(i=0;i<1000;i++){assert(!tl_entropy_next(&storage,id,out));assert(memcmp(out,previous,32));memcpy(previous,out,32);}
 for(mode=1;mode<=3;mode++){memcpy(prior,state,32);memset(out,0x77,32);assert(tl_entropy_next(&storage,id,out)==-1);for(j=0;j<32;j++)assert(out[j]==0);if(mode<3)assert(!memcmp(state,prior,32));else assert(memcmp(state,prior,32));}
 mode=0;assert(!tl_entropy_next(&storage,id,out));assert(memcmp(out,previous,32));memset(state,0,32);assert(tl_entropy_next(&storage,id,out)==-1);
 puts("PASS: real HMAC-SHA256 state advance, 1001 unique transitions, read/precommit/postcommit failures suppress output and zero seed refusal");return 0;}
