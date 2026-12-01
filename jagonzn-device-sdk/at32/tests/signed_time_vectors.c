#include "jagonzn_signed_time.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char id[32]={1},nonce[32]={2},req[80],response[160],one=1;
static const unsigned char *key;static uint64_t utc;static uint32_t error;
static void put(unsigned char *p,uint64_t v,unsigned n){unsigned i;for(i=0;i<n;i++)p[i]=(unsigned char)(v>>(8*i));}
static void sign_response(void){br_sha256_context sha;unsigned char hash[32];br_ec_private_key sk={BR_EC_secp256r1,&one,1};br_sha256_init(&sha);br_sha256_update(&sha,response,96);br_sha256_out(&sha,hash);assert(br_ecdsa_i31_sign_raw(&br_ec_p256_m31,&br_sha256_vtable,hash,&sk,response+96)==64);}
static void prepare(tl_time_challenge *s,uint32_t tick){memset(s,0,sizeof(*s));assert(!tl_time_begin(s,id,nonce,tick,1704067200000ULL,req));memset(response,0,160);memcpy(response,"TLTR",4);response[4]=1;response[6]=160;memcpy(response+16,id,32);memcpy(response+48,nonce,32);put(response+80,1792650000000ULL,8);put(response+88,1000,4);sign_response();}
int main(void){tl_time_challenge s;size_t n;unsigned i;key=br_ec_p256_m31.generator(BR_EC_secp256r1,&n);assert(n==65);
 prepare(&s,100);assert(!tl_time_accept(&s,key,response,160,200,&utc,&error));assert(utc==1792650000050ULL&&error==200);assert(tl_time_accept(&s,key,response,160,201,&utc,&error)==-1);assert(tl_time_begin(&s,id,nonce,202,1704067200000ULL,req)==-1);
 for(i=0;i<160;i++){prepare(&s,100);utc=7;error=8;assert(tl_time_accept(&s,key,response,i,200,&utc,&error)==-1);assert(utc==7&&error==8);}
 prepare(&s,100);response[96]^=1;assert(tl_time_accept(&s,key,response,160,200,&utc,&error)==-1);
 prepare(&s,100);response[16]^=1;sign_response();assert(tl_time_accept(&s,key,response,160,200,&utc,&error)==-1);
 prepare(&s,100);response[48]^=1;sign_response();assert(tl_time_accept(&s,key,response,160,200,&utc,&error)==-1);
 prepare(&s,100);put(response+80,1704067199999ULL,8);sign_response();assert(tl_time_accept(&s,key,response,160,200,&utc,&error)==-1);
 prepare(&s,100);put(response+88,10,4);sign_response();assert(tl_time_accept(&s,key,response,160,200,&utc,&error)==-1);
 prepare(&s,100);assert(tl_time_accept(&s,key,response,160,1001,&utc,&error)==-1&&!s.active);
 prepare(&s,0xfffffff0u);assert(!tl_time_accept(&s,key,response,160,0x10,&utc,&error)&&error==132);
 prepare(&s,100);nonce[0]++;assert(!tl_time_begin(&s,id,nonce,101,1704067200000ULL,req));assert(tl_time_accept(&s,key,response,160,200,&utc,&error)==-1);nonce[0]--;
 puts("PASS: real P-256/SHA256 signing and verification, all 160 truncations, consumed/new-challenge replay, identity/nonce mismatch, tampering, rollback, TTL/timeout and tick wrap");return 0;}
