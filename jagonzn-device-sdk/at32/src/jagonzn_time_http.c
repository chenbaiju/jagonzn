/*
 * 文件实现概述：L3A 签名授时 HTTP/1.1 请求编码与严格流式响应解析实现（jagonzn_time_http.h）。
 * 安全解析约束：
 *   - 编码端先通过 tl_long_config_validate(..., tl_config_p256_point) 复核配置合法性，防非法主机名注入报文头；
 *   - 解码端严格拒绝任何 HTTP 请求/响应走私风险特征：拒绝 Transfer-Encoding、拒绝折行或前导空白头名、
 *     拒绝缺省/重复/非 "160" 的 Content-Length、限定响应头 <= 352B（总长 <= 512B）、仅接受 HTTP/1.0 或 1.1 的 200 响应，
 *     且不允许正文字节数多于 160 字节（防粘包/尾随脏数据）。
 */
#include "jagonzn_time_http.h"
#include "jagonzn_config_security.h"
#include <string.h>

/* 溢出安全的定长缓冲追加辅助：校验剩余空间足够后拷贝 len 字节并推进 *n；空间不足返回 -1。 */
static int append(unsigned char *p,size_t cap,size_t *n,const void *s,size_t len){if(*n>cap||len>cap-*n)return -1;memcpy(p+*n,s,len);*n+=len;return 0;}

/*
 * 功能：拼装 POST /device/bootstrap/time HTTP/1.1 请求头与 80 字节二进制挑战体。
 * 报文格式：
 *   POST /device/bootstrap/time HTTP/1.1\r\n
 *   Host: <hostname>:<time_port>\r\n
 *   Content-Type: application/octet-stream\r\n
 *   Content-Length: 80\r\n
 *   Connection: close\r\n\r\n
 *   <80 字节二进制 challenge>
 */
int tl_time_http_request(const tl_long_config *c,const unsigned char challenge[80],unsigned char *p,size_t cap,size_t *written){
 static const char start[]="POST /device/bootstrap/time HTTP/1.1\r\nHost: ";
 static const char tail[]="\r\nContent-Type: application/octet-stream\r\nContent-Length: 80\r\nConnection: close\r\n\r\n";
 char port[5],reverse[5];unsigned v,i=0,j;size_t n=0;
 if(!c||!challenge||!p||!written||cap<320||tl_long_config_validate(c,tl_config_p256_point))return -1;
 /* 将 16 位无符号端口号转换为无前导零的十进制 ASCII 字符串（最多 5 位：65535）。 */
 v=c->time_port;do{reverse[i++]=(char)('0'+v%10);v/=10;}while(v);for(j=0;j<i;j++)port[j]=reverse[i-1-j];
 if(append(p,cap,&n,start,sizeof(start)-1)||append(p,cap,&n,c->hostname,strlen(c->hostname))||append(p,cap,&n,":",1)||append(p,cap,&n,port,i)||append(p,cap,&n,tail,sizeof(tail)-1)||append(p,cap,&n,challenge,80))return -1;
 *written=n;return 0;
}

/* 将 ASCII 大写字母转换为小写，用于 HTTP 字段名大小写不敏感比较。 */
static unsigned lower(unsigned c){return c>='A'&&c<='Z'?c+32:c;}

/* 将长度 n 的原始头名片段 p 与全小写字面量 s 执行大小写不敏感精确匹配；一致返回 1，否则 0。 */
static int name(const unsigned char *p,size_t n,const char *s){size_t i;if(strlen(s)!=n)return 0;for(i=0;i<n;i++)if(lower(p[i])!=(unsigned char)s[i])return 0;return 1;}

/*
 * 功能：流式校验 HTTP 响应头与固定 160 字节正文完整性。
 * 解析步骤：
 *   1. 检查输入指针非空且总长 n <= 512；扫描首个 "\r\n\r\n" 定位头部结束偏移 end；
 *      若尚未收到头结束符且已收满 352 字节（留给 160B 正文后已无余量）则拒绝，否则返回 0 继续等待；
 *   2. 校验头长 16 <= end <= 352 且状态行严格匹配 "HTTP/1.[0|1] 200[ |\r]"；
 *   3. 逐行扫描全部响应头：拒绝无冒号、空头名、行首空白（obs-fold 折行）与任何 Transfer-Encoding，
 *      要求 Content-Length 恰好出现一次且去前导空格/制表符后严格等于 "160"；
 *   4. 若总长超过 end + 160 直接拒绝（禁止尾随多余字节），不足则返 0 继续等待，恰好相等时输出 *body = p + end 返回 1。
 */
int tl_time_http_response(const unsigned char *p,size_t n,const unsigned char **body){
 size_t end=0,i,line,colon,value,finish;unsigned length_seen=0;
 if(!p||!body||n>512)return -1;
 /* 步骤 1：查找响应头结束边界 "\r\n\r\n"。 */
 for(i=0;i+3<n;i++)if(!memcmp(p+i,"\r\n\r\n",4)){end=i+4;break;}
 if(!end)return n>=352?-1:0;
 /* 步骤 2：校验响应头总长与 HTTP/1.0 或 HTTP/1.1 200 状态行。 */
 if(end>352||end<16||memcmp(p,"HTTP/1.",7)||(p[7]!='0'&&p[7]!='1')||memcmp(p+8," 200",4)||(p[12]!=' '&&p[12]!='\r'))return -1;
 /* 跳过状态行，从首条头部字段开始逐行解析。 */
 line=0;while(line+1<end&&!(p[line]=='\r'&&p[line+1]=='\n'))line++;line+=2;
 /* 步骤 3：逐行检查头部合法性、禁止 Transfer-Encoding 并校验唯一 Content-Length: 160。 */
 while(line+2<end){
  finish=line;while(finish+1<end&&!(p[finish]=='\r'&&p[finish+1]=='\n'))finish++;
  colon=line;while(colon<finish&&p[colon]!=':')colon++;if(colon==line||colon==finish)return -1;
  if(p[line]==' '||p[line]=='\t')return -1;
  value=colon+1;while(value<finish&&(p[value]==' '||p[value]=='\t'))value++;
  if(name(p+line,colon-line,"transfer-encoding"))return -1;
  if(name(p+line,colon-line,"content-length")){if(length_seen++||finish-value!=3||memcmp(p+value,"160",3))return -1;}
  line=finish+2;
 }
 /* 步骤 4：确认 Content-Length 唯一出现且总长恰好等于头部 + 160 字节正文。 */
 if(length_seen!=1||n>end+160)return -1;
 if(n<end+160)return 0;
 *body=p+end;return 1;
}
