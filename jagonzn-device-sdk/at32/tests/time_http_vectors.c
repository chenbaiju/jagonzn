#include "jagonzn_time_http.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void){unsigned char response[512];const unsigned char *body=0;size_t header,n,i;const char *good="HTTP/1.0 200 OK\r\nContent-Length: 160\r\n\r\n";header=strlen(good);memcpy(response,good,header);memset(response+header,0x55,160);n=header+160;
 for(i=0;i<n;i++)assert(tl_time_http_response(response,i,&body)==0);
 assert(tl_time_http_response(response,n,&body)==1&&body==response+header);
 assert(tl_time_http_response(response,n+1,&body)==-1);
 response[9]='5';assert(tl_time_http_response(response,n,&body)==-1);
 good="HTTP/1.1 200 OK\r\nContent-Length: 160\r\nContent-Length: 160\r\n\r\n";header=strlen(good);memcpy(response,good,header);assert(tl_time_http_response(response,header+160,&body)==-1);
 good="HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 160\r\n\r\n";header=strlen(good);memcpy(response,good,header);assert(tl_time_http_response(response,header+160,&body)==-1);
 memset(response,'x',512);assert(tl_time_http_response(response,352,&body)==-1);assert(tl_time_http_response(response,513,&body)==-1);
 puts("PASS: fragmented HTTP response, exact bounded body, status, duplicate length, chunked transfer, trailing data and header size refusal");return 0;}
