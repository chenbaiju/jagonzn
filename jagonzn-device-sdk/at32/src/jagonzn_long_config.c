/*
 * 文件实现概述：Jagonzn L3B 长效配置字段校验与 768 字节规范二进制编解码实现。
 *
 * 规范二进制线格式（"TLCF" v2，固定 768 字节，多字节整数均为小端序）：
 *   [0..3]     (4B)  : 魔数 "TLCF"（Jagonzn Config Format）
 *   [4..5]     (2B)  : 格式版本号 = 2
 *   [6..7]     (2B)  : 总长度 = 768
 *   [8..9]     (2B)  : time_port（签名时间服务端口）
 *   [10..15]   (6B)  : 保留字节，必须全 0
 *   [16..80]   (65B) : hostname（NUL 结尾且尾零填充）
 *   [81..145]  (65B) : project（NUL 结尾且尾零填充）
 *   [146..210] (65B) : device（NUL 结尾且尾零填充）
 *   [211..275] (65B) : client_id（NUL 结尾且尾零填充）
 *   [276..340] (65B) : credential_ref（以 "slot:" 开头，NUL 结尾且尾零填充）
 *   [341..373] (33B) : model（MAJOR.MINOR.PATCH，NUL 结尾且尾零填充）
 *   [374..377] (4B)  : ip（4 字节 IPv4 地址）
 *   [378..379] (2B)  : port（MQTT/TLS 服务端口）
 *   [380..381] (2B)  : dn_size（1..256）
 *   [382..637] (256B): ca_dn（DER Subject DN，尾零填充）
 *   [638..702] (65B) : ca_point（未压缩 P-256 公钥点）
 *   [703..767] (65B) : time_point（未压缩 P-256 公钥点）
 *
 * 核心安全不变量：
 * - 所有定长字段的尾随未使用字节必须严格全零，防止内存残留泄露或隐蔽字段绕过比对。
 * - 双公钥点必须同时满足首字节 0x04 及外部密码库曲线点校验。
 * - 编码拒绝缓冲区重叠，解码采用临时对象提交避免失败残留半成品配置。
 */
#include "jagonzn_long_config.h"
#include <string.h>
/* 判断字节是否为 ASCII 字母或十进制数字（A-Z、a-z、0-9）。 */
static int alpha(unsigned char c) { return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9'); }
/*
 * 校验定长标识符字符串：
 * - 非空且必须在 cap 字节内包含 NUL 终止符；
 * - 首个 NUL 之后直至 cap-1 必须全部为 0（防尾随脏字节）；
 * - 首字符必须为字母或数字；
 * - 正文字符仅允许字母、数字、'-'，当 mode != 1 时额外允许 '_'。
 */
static int text(const char *s,size_t cap,int mode) {
 size_t i,n=0; while(n<cap&&s[n])n++; if(!n||n==cap)return 0;
 for(i=n+1;i<cap;i++)if(s[i])return 0;
 for(i=0;i<n;i++)if(!alpha((unsigned char)s[i])&&s[i]!='-'&&(mode!=1&&s[i]!='_'))return 0;
 return alpha((unsigned char)s[0]);
}
/*
 * 校验 65 字节定长服务端主机名：
 * - 非空、以 NUL 结尾且尾随填充全 0；
 * - 按 '.' 切分的每个标签长度须在 1..63 之间，仅含字母/数字/'-'，且首尾不得为 '-'。
 */
static int host(const char *s) {
 size_t n=0,i,start=0;while(n<65&&s[n])n++;if(!n||n==65)return 0;
 for(i=n+1;i<65;i++)if(s[i])return 0;
 for(i=0;i<=n;i++) { if(i==n||s[i]=='.') {
  if(i==start||i-start>63||s[start]=='-'||s[i-1]=='-')return 0;
  start=i+1;
 } else if(!alpha((unsigned char)s[i])&&s[i]!='-')return 0; }
 return 1;
}
/*
 * 校验 33 字节定长物模型版本号：
 * - 严格匹配三段十进制数 MAJOR.MINOR.PATCH；
 * - 每段值域 0..65535，多位数禁止出现前导 '0'；
 * - 结束符 NUL 之后的尾随字节必须全 0。
 */
static int model(const char *s) {
 unsigned part,n;size_t i=0,j;
 for(part=0;part<3;part++) {
  j=i;n=0;if(i>=32)return 0;
  if(s[i]<'0'||s[i]>'9')return 0;
  while(i<32&&s[i]>='0'&&s[i]<='9'){n=n*10u+(unsigned)(s[i++]-'0');if(n>65535)return 0;}
  if(i-j>1&&s[j]=='0')return 0;
  if(part<2){if(i>=32)return 0;if(s[i++]!='.')return 0;}else if(s[i])return 0;
 }
 for(j=i+1;j<33;j++)if(s[j])return 0;
 return 1;
}
/*
 * 全量校验长效配置结构：
 * 1. 核对指针与公钥点验证回调非空；
 * 2. 校验主机名、项目/设备/客户端标识、"slot:" 凭据槽引用、物模型版本、非零端口与 DN 长度；
 * 3. 过滤非法 IPv4 首段（0 未指定、127 回环、>=224 组播/保留、255 广播）；
 * 4. 校验 ca_dn 有效区间非全零且尾部填充全零；
 * 5. 校验 ca_point 与 time_point 均以 0x04 未压缩前缀开头并通过外部 P-256 曲线点验证。
 */
int tl_long_config_validate(const tl_long_config *c,tl_config_point_validator point) {
 unsigned i,nonzero=0;
 if(!c||!point||!host(c->hostname)||!text(c->project,65,0)||!text(c->device,65,0)||
    !text(c->client_id,65,0)||strncmp(c->credential_ref,"slot:",5)||
    !text(c->credential_ref+5,60,0)||!model(c->model)||!c->port||!c->time_port||!c->dn_size||c->dn_size>256)return -1;
 if(!c->ip[0]||c->ip[0]==127||c->ip[0]>=224||c->ip[0]==255)return -1;
 for(i=0;i<c->dn_size;i++)nonzero|=c->ca_dn[i];
 if(!nonzero)return -1;
 for(i=c->dn_size;i<256;i++)if(c->ca_dn[i])return -1;
 if(c->ca_point[0]!=4||c->time_point[0]!=4||!point(c->ca_point)||!point(c->time_point))return -1;
 return 0;
}
/* 16 位无符号整数的小端序编码与解码辅助函数。 */
static void w16(unsigned char *p,unsigned v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static unsigned r16(const unsigned char *p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
/*
 * 将已通过校验的长效配置编码为 768 字节 "TLCF" v2 二进制载荷。
 * 编码前拒绝输出区与输入结构体的地址区间重叠，并先整体清零以保证保留字节为 0。
 */
int tl_long_config_encode(const tl_long_config *c,tl_config_point_validator point,unsigned char *p,size_t n) {
 if(!p||!c||n!=768||tl_long_config_validate(c,point))return -1;
 if((uintptr_t)p>=(uintptr_t)c ? (uintptr_t)p-(uintptr_t)c<sizeof(*c) : (uintptr_t)c-(uintptr_t)p<768u)return -1;
 memset(p,0,n);memcpy(p,"TLCF",4);w16(p+4,2);w16(p+6,768);w16(p+8,c->time_port);
 memcpy(p+16,c->hostname,65);memcpy(p+81,c->project,65);memcpy(p+146,c->device,65);
 memcpy(p+211,c->client_id,65);memcpy(p+276,c->credential_ref,65);memcpy(p+341,c->model,33);
 memcpy(p+374,c->ip,4);w16(p+378,c->port);w16(p+380,c->dn_size);
 memcpy(p+382,c->ca_dn,256);memcpy(p+638,c->ca_point,65);memcpy(p+703,c->time_point,65);return 0;
}
/*
 * 将 768 字节 "TLCF" v2 二进制载荷解码为长效配置：
 * 1. 验证魔数 "TLCF"、版本 2、总长度 768 以及 [10..15] 保留字节全零；
 * 2. 解包到栈上临时对象 value，调用 tl_long_config_validate 执行完整业务及公钥点验证；
 * 3. 全部通过后才原子拷贝到 *c，失败时不修改调用方结构体。
 */
int tl_long_config_decode(const unsigned char *p,size_t n,tl_config_point_validator point,tl_long_config *c) {
 tl_long_config value;unsigned i;
 if(!p||!c||n!=768||memcmp(p,"TLCF",4)||r16(p+4)!=2||r16(p+6)!=768)return -1;
 for(i=10;i<16;i++)if(p[i])return -1;
 memset(&value,0,sizeof(value));memcpy(value.hostname,p+16,65);memcpy(value.project,p+81,65);
 memcpy(value.device,p+146,65);memcpy(value.client_id,p+211,65);memcpy(value.credential_ref,p+276,65);
 memcpy(value.model,p+341,33);memcpy(value.ip,p+374,4);value.port=(uint16_t)r16(p+378);value.time_port=(uint16_t)r16(p+8);value.dn_size=(uint16_t)r16(p+380);
 memcpy(value.ca_dn,p+382,256);memcpy(value.ca_point,p+638,65);memcpy(value.time_point,p+703,65);
 if(tl_long_config_validate(&value,point))return -1;
 *c=value;return 0;
}
