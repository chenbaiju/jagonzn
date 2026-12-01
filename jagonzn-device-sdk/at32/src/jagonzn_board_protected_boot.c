/*
 * 文件实现概述：L3A 真实片内受保护启动供应实现（jagonzn_board_boot.h 的量产安全实现）。
 * 真正的片内供应实现：保护/材料/已安装状态缺失即拒绝，不自动置备。
 * 硬件与安全依赖：
 *   - AT32F415 硬件读保护（RDP）与安全库区（sLib，代码页 115 / 数据页 116），由 jagonzn_slib_material.h 校验；
 *   - 三个互不重叠的双页 Flash 分区（jagonzn_config_flash.h）：
 *     1) 长效配置区（0x08017000..0x08017800，以只读 allow_write=0 打开）；
 *     2) 早期锁控来源区（0x08017800..0x08018000，以可写 allow_write=1 打开）；
 *     3) 演进种子区（0x08018000..0x08018800，以可写 allow_write=1 打开）；
 *   - 一次性单调半字计数器（0x08018800..0x08019800，2048 个半字），防种子回滚；
 *   - BearSSL HMAC-SHA256，用于以域隔离方式派生早期存储身份摘要而不导出原始设备密钥。
 * 内存分时复用策略：
 *   将 tl_startup_session 与 tl_seed_store 打包为 startup_storage，申请 tl_client_startup_workspace
 *   提供的未初始化 TLS 缓冲区作为暂存区；一旦启动完成并调用 tl_client_init，该区立即清零归还给 TLS/MQTT。
 */
#include "jagonzn_board_boot.h"
#include "jagonzn_slib_material.h"
#include "jagonzn_seed_counter.h"
#include "jagonzn_config_flash.h"
#include "bearssl.h"
#include <string.h>

/* 启动阶段暂存聚合体：放置于未初始化的 TLS 共享工作区内，客户端初始化前有效，交接后销毁。 */
typedef struct {tl_startup_session session;tl_seed_store seed;} startup_storage;
/* 指向由 tl_client_startup_workspace 分配的共享启动工作区。 */
static startup_storage *startup;
/* 早期锁控记录存储句柄：客户端就绪前写入、就绪后持续导入 outbox，因此须驻留静态区而非共享 TLS 工作区。 */
static tl_early_store early;

/* 绑定设备 32 字节身份的 sLib 根访问上下文，供配置密钥回调和凭据查询回调复用。 */
static tl_slib_context root_context;
/* 长效配置加载源描述体，复用 startup->seed.page 作为 1024B 临时读页缓冲以节省静态 RAM。 */
static tl_boot_config_source config;
/* 三个独立双页 Flash 分区的存储接口抽象：config(只读)、early(可写)、seed(可写)。 */
static tl_config_storage config_port,early_port,seed_port;
/* 与上述三个存储接口对应的 Flash 分区上下文（保存基址与读写权限）。 */
static tl_config_flash_context config_flash,early_flash,seed_flash;
/* 演进种子对应的一次性单调半字计数器句柄。 */
static tl_seed_counter counter;
/* 演进熵存储接口句柄，由 tl_seed_store_init 填充 read/advance 回调。 */
static tl_entropy_storage entropy;

/* 使用 volatile 字节指针清零敏感缓冲区，防止编译器将栈上秘密擦除代码优化消除。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}

/*
 * 功能：采用与运行期 tl_client_journal_digest 同源的域隔离 HMAC-SHA256 构造来源身份摘要，
 *       用于绑定早期锁控记录分区的设备+项目+模型身份域，全程不导出原始 token 密钥。
 * 输入构成：HMAC-SHA256(key=64B token, msg="Jagonzn/JG-M01/command/v1" || project\0 || device\0 || "source-identity/v1")。
 */
static void source_identity(const tl_long_config *c,const char token[65],unsigned char out[32]){
 br_hmac_key_context k;br_hmac_context h;br_hmac_key_init(&k,&br_sha256_vtable,token,64);br_hmac_init(&h,&k,32);
 br_hmac_update(&h,"Jagonzn/JG-M01/command/v1",sizeof("Jagonzn/JG-M01/command/v1")-1);
 br_hmac_update(&h,c->project,strlen(c->project)+1);br_hmac_update(&h,c->device,strlen(c->device)+1);
 br_hmac_update(&h,"source-identity/v1",18);br_hmac_out(&h,out);wipe(&k,sizeof(k));wipe(&h,sizeof(h));
}

/*
 * 功能：装配并严格核验真实片内自主启动材料；任意一环校验失败均立即中止并擦除栈上临时秘密。
 * 执行步骤：
 *   1. 读取并校验 sLib 受保护材料（含 RDP 与 sLib 页范围检查），并向客户端申请未初始化的共享启动工作区；
 *   2. 将 32 字节设备身份绑定到 root_context；
 *   3. 初始化配置区(只读)、早期记录区(可写)、种子区(可写)、一次性单调计数器以及演进种子存储；
 *   4. 构造 config 加载源（借用 startup->seed.page 作为 1024B 读缓冲），预解封验证长效配置、
 *      核对 credential_ref 与 sLib 槽位引用完全一致，并验证演进种子可读（不在此处消费计数器）；
 *   5. 基于设备 token 与长效配置派生来源身份摘要，结合模型版本计算早期存储域并打开独占 early 分区；
 *   6. 填充板级核定的运行特性 out->features（owned_pages、物模型版本、UTC 偏移、时钟不确定度及全部锁控能力位图）；
 *   7. 交付各句柄指针与授时底限 1704067200000ULL（2024-01-01T00:00:00Z），最后在 done 处擦除全部临时秘密。
 */
int tl_board_boot_materials(tl_board_boot_inputs *out){
 tl_slib_material m;tl_long_config decoded;unsigned char id[32],digest[32],domain[32],check_seed[32];int result=-1;
 if(!out)return -1;
 memset(out,0,sizeof(*out));memset(&m,0,sizeof(m));memset(&decoded,0,sizeof(decoded));
 {
  void *workspace=0;
  /* 步骤 1：加载 sLib 受保护材料并申请未初始化的 TLS 共享启动工作区。 */
  if(tl_slib_material_load(&m)||tl_client_startup_workspace(sizeof(startup_storage),&workspace))goto done;
  startup=workspace;
  memcpy(root_context.identity,m.credential.identity,32);
  /* 步骤 2：初始化独立 Flash 分区（配置只读、早期记录与种子可写）、单调计数器与演进种子状态机。 */
  if(tl_config_flash_init(&config_flash,0,&config_port)||tl_early_flash_init(&early_flash,1,&early_port)||tl_seed_flash_init(&seed_flash,1,&seed_port)||
     tl_seed_counter_init(&root_context,&counter)||tl_seed_store_init(&startup->seed,m.credential.identity,&seed_port,&counter,&entropy))goto done;
  /* 步骤 3：配置长效配置加载源，预校验认证配置、凭据引用匹配性以及演进种子可读性。 */
  memset(&config,0,sizeof(config));config.storage=&config_port;memcpy(config.identity,m.credential.identity,32);config.key=tl_slib_config_key;config.key_context=&root_context;config.page=startup->seed.page;
  if(tl_boot_config_load(&config,&decoded,id)||strcmp(m.credential.reference,decoded.credential_ref)||entropy.read(entropy.context,check_seed))goto done;
  /* 步骤 4：派生来源身份摘要，绑定模型版本并打开独占早期锁控记录分区。 */
  source_identity(&decoded,m.credential.token,digest);
  if(tl_early_domain_parts(digest,decoded.model,domain)||tl_early_open(&early,&early_port,domain))goto done;
  /* 步骤 5：装配板级核定的运行时特性与协议能力集合（开放全量已核验锁控操作、旧远程空闲兼容及防拆通知）。 */
  memset(&out->features,0,sizeof(out->features));out->features.ready=TL_RUNTIME_FEATURE_READY;out->features.version=1;out->features.owned_pages=m.owned_pages;
  memcpy(out->features.model_version,decoded.model,33);out->features.lock_utc_offset_minutes=m.lock_utc_offset_minutes;out->features.clock_uncertainty_ms=m.clock_uncertainty_ms;
  out->features.protocol.verified_operations=((1u<<TL_CTL_OPERATION_COUNT)-1u)|TL_CTL_LEGACY_REMOTE_IDLE|TL_CTL_TAMPER_NOTICE;
  out->features.protocol.delay_max=255;out->features.protocol.buzzer_values=0xffffffffu;memset(out->features.protocol.voices,255,32);
 }
 /* 步骤 6：发布自主启动句柄与最小可信 UTC 底限（2024-01-01 00:00:00.000 UTC）。 */
 out->session=&startup->session;out->early=&early;out->config=&config;out->entropy=&entropy;out->credential=tl_slib_credential;out->credential_context=&root_context;
 out->minimum_utc=1704067200000ULL;result=0;
 /* 统一收尾：无论成功或失败，均擦除栈上 sLib 明文材料、已解码配置、种子与派生摘要。 */
 done:wipe(&m,sizeof(m));wipe(&decoded,sizeof(decoded));wipe(check_seed,32);wipe(digest,32);wipe(domain,32);return result;
}
