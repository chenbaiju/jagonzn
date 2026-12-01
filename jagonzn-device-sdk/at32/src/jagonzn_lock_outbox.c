/*
 * 实现概述：锁具持久化上行队列（Outbox）及三银行（主队列/隔离归档/报警溢出）双页代际存储实现。
 * 1024 字节单页二进制布局（A/B 双页乒乓原子写）：
 *   0..3      : 页头魔数 0x31514C54（小端 ASCII "TLQ1"）
 *   4..7      : 单调代际号 generation（非 0，回绕跳过 0；双页合法时按半圈模差择新）
 *   8..11     : 有效条目数 count（0 ～ TL_OUTBOX_LIMIT=9）
 *   12..35    : 去重水位头（共 24 字节，与 tl_lock_outbox 中 count_known..door_utc 6 个 uint32 同序）：
 *                 count_known(0/1), unlock_count, notice_active(0/13/15), door_known(0/1), door(0/1), door_utc
 *   36..39    : 页格式版本 version：
 *                 v3 = 基础版；v4 = 启用防拆去重水位（976..987）与 flags bit4；
 *                 v5 = 混合模型迁移期，启用 legacy_model（988..993）与条目 reserved(0=旧模型/1=新模型)
 *   40..72    : 当前绑定物模型版本字符串 model_version（33 字节含 '\0'）
 *   76..79    : 计数归零重置纪元 count_epoch_utc
 *   80..943   : 最多 9 条 96 字节 tl_outbox_entry（source_id 16B + message_ids 48B + raw 16B + 4 个 uint32）
 *   944..975  : 32 字节设备密钥域身份摘要 identity_digest
 *   976..987  : v4/v5 防拆去重水位（tamper_known, tamper_utc, tamper_count）
 *   988..993  : v5 旧物模型三段号 legacy_model[3]（3 个小端 uint16，且必与 model_version 不同）
 *   994..1015 : v5 保留填充区（强制全 0xFF）
 *   1016..1019: 偏移 0..1015 的 IEEE 802.3 CRC-32
 *   1020..1023: 页尾提交魔数 0x43514C54（小端 ASCII "TLQC"，先写读回前 1020B，最后写此 4B 再读回）
 */
#include "jagonzn_lock_outbox.h"
#include <string.h>
#include <stdio.h>
#include "jagonzn_format.h"
static int saved_id(void *, char [37]);

/* 校验 16 字节锁控记录尾部 Dallas/Maxim CRC-8（多项式 0x8C）；匹配返回 1，否则返回 0。 */
static int record_valid(const unsigned char raw[16])
{
    unsigned i, bit;
    unsigned char crc = 0;
    for (i = 0; i < 15; ++i) { crc ^= raw[i]; for (bit = 0; bit < 8; ++bit) crc = (crc>>1)^((crc&1) ? 0x8C : 0); }
    return crc == raw[15];
}

/* 按小端字节序读取 32 位无符号整数（小端目标直接 memcpy 复用有界拷贝）。 */
static uint32_t get32(const unsigned char *p)
{
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    uint32_t value; memcpy(&value,p,4); return value;
#else
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
#endif
}

/* 按小端字节序写入 32 位无符号整数。 */
static void put32(unsigned char *p, uint32_t n)
{
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    memcpy(p,&n,4);
#else
    unsigned i; for (i = 0; i < 4; ++i) p[i] = (unsigned char)(n>>(i*8));
#endif
}

/* 计算标准 IEEE 802.3 CRC-32；在 v2 共享 ABI 下直接复用 Bootloader 导出的 tl_upgrade_crc32 节省 Flash。 */
static uint32_t crc32(const unsigned char *p, size_t size)
{
#if defined(TL_NATIVE_V2_SHARED_ABI)
    extern uint32_t tl_upgrade_crc32(const unsigned char *,size_t);
    return tl_upgrade_crc32(p,size);
#else
    uint32_t crc = 0xFFFFFFFFu;
    unsigned i;
    while (size--) { crc ^= *p++; for (i = 0; i < 8; ++i) crc = (crc>>1)^((crc&1) ? 0xEDB88320u : 0); }
    return ~crc;
#endif
}

/* 将规范 UUIDv7 文本解析为 16 字节二进制形式；成功返回 0。 */
static int pack_id(const char *id, unsigned char out[16])
{ return tl_uuid7_parse(id, out, NULL); }

/* 将 16 字节二进制 UUID 格式化为规范小写文本（36 字符 + '\0'）。 */
static void unpack_id(const unsigned char raw[16], char out[37])
{ tl_uuid_format(raw, out); }

/* 将旧物模型三段号格式化为 "major.minor.patch" 文本。 */
static void legacy_text(const uint16_t parts[3], char out[18])
{ snprintf(out,18,"%u.%u.%u",(unsigned)parts[0],(unsigned)parts[1],(unsigned)parts[2]); }

/* 版本槽固定为三个小端 uint16；小端目标复用有界复制，大端宿主仍逐字节转换。 */
static void legacy_read(uint16_t parts[3], const unsigned char *raw)
{
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    memcpy(parts,raw,6);
#else
    unsigned i; for(i=0;i<3;++i) parts[i]=(uint16_t)((unsigned)raw[i*2]|(unsigned)raw[i*2+1]<<8);
#endif
}

/* 将旧物模型三段号按三个小端 uint16 写入页缓冲。 */
static void legacy_write(unsigned char *raw, const uint16_t parts[3])
{
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    memcpy(raw,parts,6);
#else
    unsigned i; for(i=0;i<3;++i) { raw[i*2]=(unsigned char)parts[i]; raw[i*2+1]=(unsigned char)(parts[i]>>8); }
#endif
}

/*
 * 整页完整性与不变量校验：
 *   1) 核验页头魔数 "TLQ1"、非 0 代际、count<=9、水位枚举域、页版本(3/4/5)、合法模型版本串、CRC-32 与页尾 "TLQC"；
 *   2) v5 页额外校验 legacy_model 须与当前 model_version 不同且 994..1015 保留区全为 0xFF；
 *   3) 逐条校验 96B 原件的 valid(<=3)、flags 合法位、reserved 范围、记录 CRC8、防拆约束（tamper_known==1 且 raw[8..14]==0），
 *      以及全页所有 source_id 与 message_ids 均符合 UUIDv7(版本 7/变体 RFC4122) 且全页互不重复。
 */
static int valid(const unsigned char page[1024])
{
    unsigned i, j, k, count = get32(page+8),version=get32(page+36);
    if (get32(page) != 0x31514C54u || !get32(page+4) || count > TL_OUTBOX_LIMIT ||
        get32(page+12) > 1 || (get32(page+20) != 0 && get32(page+20) != 13 && get32(page+20) != 15) ||
        get32(page+24) > 1 || get32(page+28) > 1 ||
        (version != 3 && version != 4 && version != 5) || !memchr(page+40, 0, 33) ||
        !tl_mqtt_model_version_valid((const char *)page+40) ||
        (version>=4 && get32(page+976)>1) ||
        get32(page+1016) != crc32(page, 1016) || get32(page+1020) != 0x43514C54u) return 0;
    if(version==5) {
        uint16_t parts[3]; char old[18];
        legacy_read(parts,page+988);
        legacy_text(parts,old);
        if(!strcmp(old,(const char *)page+40)) return 0;
        for(i=994;i<1016;++i) if(page[i]!=255) return 0;
    }
    for (i = 0; i < count; ++i) {
        const unsigned char *e = page+80+i*96;
        if (get32(e+80) > 3 || (get32(e+84)&~(version>=4 ? 31u : 15u)) ||
            get32(e+92)>(version==5 ? 1u : 0u) || !record_valid(e+64)) return 0;
        if (get32(e+84)&16) {
            if (get32(page+976)!=1 || get32(e+80) || (get32(e+84)&9)) return 0;
            for (j=8;j<15;++j) if(e[64+j]) return 0;
        }
        for (j = 0; j < 4; ++j) {
            const unsigned char *id = e+j*16;
            if (id[6]>>4 != 7 || id[8]>>6 != 2) return 0;
            if(tl_uuid_in(id,e,j)) return 0;
            for(k=0;k<i;++k) if(tl_uuid_in(id,page+80+k*96,4)) return 0;
        }
    }
    return 1;
}

/*
 * 只读打开双页队列并装载较新有效代际：
 *   - 首先断言结构布局与持久页字节合同（sizeof(tl_outbox_entry)==96，count_known..door_utc 连续 24B）；
 *   - 若双页均无效：仅当双页 2048 字节全为 0xFF 才视作全新空队列（置 active_page=1 以便首次写入落入页 0），
 *     否则判 TL_JOURNAL_CORRUPT；
 *   - 若双页均有效：禁止同代际或恰好相差 0x80000000 的半圈歧义，按无符号模差择新并按页版本号加载扩展字段。
 */
int tl_lock_outbox_open(tl_lock_outbox *q, const tl_journal_storage *storage)
{
    unsigned char pages[2][1024];
    unsigned a, b, selected, i;
    uint32_t x, y;
    const unsigned char *p;
    if (!q || !storage || !storage->read || !storage->erase || !storage->write || (sizeof(tl_outbox_entry) != 96 || offsetof(tl_lock_outbox,door_utc)-offsetof(tl_lock_outbox,count_known)!=20)) return -1;
    memset(q, 0, sizeof(*q)); q->storage = *storage;
    if (storage->read(storage->context, 0, pages[0]) || storage->read(storage->context, 1, pages[1])) return TL_JOURNAL_IO;
    a = (unsigned)valid(pages[0]); b = (unsigned)valid(pages[1]);
    if (!a && !b) {
        for (i = 0; i < sizeof(pages); ++i) if (((unsigned char *)pages)[i] != 255) return TL_JOURNAL_CORRUPT;
        q->ready = 1; q->active_page = 1; return 0;
    }
    x = get32(pages[0]+4); y = get32(pages[1]+4);
    if (a && b && (x == y || (uint32_t)(x-y) == 0x80000000u)) return TL_JOURNAL_CORRUPT;
    selected = a && b ? ((uint32_t)(y-x) < 0x80000000u) : b;
    p = pages[selected]; q->generation = get32(p+4); q->count = get32(p+8); q->active_page = selected;
    memcpy(&q->count_known,p+12,24);
    memcpy(q->model_version, p+40, 33);
    q->count_epoch_utc=get32(p+76);
    if (get32(p+36)>=4) memcpy(&q->tamper_known,p+976,12);
    if(get32(p+36)==5) {
        q->mixed_models=1;
        legacy_read(q->legacy_model,p+988);
    }
    memcpy(q->identity_digest,p+944,32);
    memcpy(q->entries,p+80,q->count*96);
    q->ready = 1; return 0;
}

/*
 * 两阶段乒乓原子写页：
 *   1) 目标页为 active_page ^ 1，代际递增（回绕跳过 0）；按当前特性自动选择页版本 3/4/5；
 *   2) 擦除目标页 -> 写入前 1020 字节（含数据与 CRC-32）-> 读回逐字节校验；
 *   3) 单独写入末尾 4 字节提交魔数 "TLQC" -> 整页 1024 字节读回校验；
 *   4) 任一步失败即置 q->ready=0 阻止后续脏写并返回 TL_JOURNAL_IO（原活动页保持完好）。
 */
static int save(tl_lock_outbox *q)
{
    unsigned char page[1024], check[1024];
    unsigned target = q->active_page^1;
    uint32_t generation = q->generation+1;
    if (!generation) generation = 1;
    memset(page, 255, sizeof(page)); put32(page, 0x31514C54u); put32(page+4, generation); put32(page+8, q->count);
    memcpy(page+12,&q->count_known,24); put32(page+36,q->mixed_models ? 5 : q->tamper_known ? 4 : 3);
    if(q->tamper_known || q->mixed_models) memcpy(page+976,&q->tamper_known,12);
    if(q->mixed_models) {
        legacy_write(page+988,q->legacy_model);
    }
    memcpy(page+40, q->model_version, 33);
    put32(page+76,q->count_epoch_utc);
    memcpy(page+944,q->identity_digest,32);
    memcpy(page+80,q->entries,q->count*96);
    put32(page+1016, crc32(page, 1016)); put32(page+1020, 0x43514C54u);
    if (q->storage.erase(q->storage.context, target) || q->storage.write(q->storage.context, target, 0, page, 1020) ||
        q->storage.read(q->storage.context, target, check) || memcmp(page, check, 1020) ||
        q->storage.write(q->storage.context, target, 1020, page+1020, 4) ||
        q->storage.read(q->storage.context, target, check) || memcmp(page, check, 1024)) {
        q->ready = 0; return TL_JOURNAL_IO;
    }
    q->generation = generation; q->active_page = target; return 0;
}

/* 绑定或验证当前物模型版本；存在未确认条目或混合模型态时，不允许改写版本。 */
int tl_lock_outbox_model(tl_lock_outbox *q, const char *version)
{
    if (!q || !q->ready || !tl_mqtt_model_version_valid(version)) return -1;
    if ((q->count || q->mixed_models) && strcmp(q->model_version, version)) return TL_LOCK_CONFLICT;
    strcpy(q->model_version, version); return 0;
}

/*
 * 显式离线模型迁移（升级至 v5 混合模型页）：
 *   - 要求代际精确匹配、队列非空、当前未处于混合态、已绑定设备身份且所有现存条目 reserved==0；
 *   - 将原模型版本解析存入 legacy_model[3]，写入新 model_version 并置 mixed_models=1 后原子落盘；
 *   - 既有条目保持 reserved=0（继续按旧模型重建），此后新入队条目自动置 reserved=1（按新模型重建）。
 */
int tl_lock_outbox_migrate_model(tl_lock_outbox *q, const char *version, uint32_t generation)
{
    unsigned i,j,identity=0;
    const char *p;
    if(!q || !q->ready || !tl_mqtt_model_version_valid(version) ||
        !tl_mqtt_model_version_valid(q->model_version)) return TL_LOCK_INVALID;
    if(q->generation!=generation || !generation || !q->count || q->mixed_models ||
        !strcmp(q->model_version,version)) return TL_LOCK_CONFLICT;
    for(i=0;i<32;++i) identity|=q->identity_digest[i];
    if(!identity) return TL_LOCK_CONFLICT;
    for(j=0;j<q->count;++j) if(q->entries[j].reserved) return TL_LOCK_CONFLICT;
    p=q->model_version;
    for(i=0;i<3;++i) {
        unsigned value=0;
        while(*p>='0' && *p<='9') value=value*10+(unsigned)(*p++-'0');
        q->legacy_model[i]=(uint16_t)value;
        if(i<2) ++p;
    }
    strcpy(q->model_version,version); q->mixed_models=1;
    return save(q);
}

/* 绑定或校验 32 字节设备密钥域身份指纹：匹配则幂等返回 0，首次在空队列绑定则落盘，任何跨域或非空改绑返回冲突。 */
int tl_lock_outbox_identity(tl_lock_outbox *q,const unsigned char digest[32])
{
    unsigned i,existing=0,value=0,difference=0;
    if (!q || !q->ready || !digest || !q->model_version[0]) return TL_LOCK_INVALID;
    for (i=0;i<32;++i) { existing|=q->identity_digest[i]; value|=digest[i]; difference|=q->identity_digest[i]^digest[i]; }
    if (!value) return TL_LOCK_INVALID;
    if (!difference) return 0;
    if (existing || q->count) return TL_LOCK_CONFLICT;
    memcpy(q->identity_digest,digest,32); return save(q);
}
/*
 * 主银行来源去重与持久入队主函数：
 *   1) 防拆来源（sensor==4）：要求 fields==0 且 raw[8..14]==0；在队列原件及 tamper_known 基线上去重，
 *      若同在 2024～2099 区间且时间戳倒退或同秒不同计数则报 TL_LOCK_CONFLICT（不静默吞并）；
 *   2) 开锁事件（非纯门磁，type in {10,11,12,14}）：
 *      - 早于或等于 count_epoch_utc 归零纪元报冲突；
 *      - 已建计数基线时，count == unlock_count 幂等返回 0，count 倒退报冲突；
 *   3) 告警事件（type==13 密码试错 / type==15 异常开门）：若 notice_active 相同则边沿去重返回 0；
 *   4) 纯门磁边沿（sensor&1 且门态已知）：与当前门态一致则去重返回 0；
 *   5) 打包 96B 条目（记录入队前序门态、v5 模型归属 reserved），调用 next 一次性分配 1 个 source_id + 3 个 message_ids
 *      并验证全队列无碰撞；随后推进对应去重水位并原子落盘，成功返回 1。
 */
int tl_lock_outbox_push(tl_lock_outbox *q, const unsigned char raw[16], unsigned fields,
    unsigned sensor, tl_lock_id_provider next, void *context)
{
    tl_outbox_entry e;
    char id[37];
    unsigned i, j, type;
    uint32_t count,utc;
    if (!q || !q->ready || !q->model_version[0] || !raw || !record_valid(raw) || fields > 3 || sensor > 4 || !next) return -1;
    utc=get32(raw); count=get32(raw+4);
    if (sensor==4) {
        if(fields) return TL_LOCK_INVALID;
        for(i=8;i<15;++i) if(raw[i]) return TL_LOCK_INVALID;
    }
    /* 防拆事件去重与乱序保护。 */
    if (sensor==4) {
        for (i=0;i<q->count;++i) if ((q->entries[i].flags&16) && !memcmp(q->entries[i].raw,raw,16)) return 0;
        if (q->tamper_known) {
            if (utc==q->tamper_utc && count==q->tamper_count) return 0;
            if ((uint32_t)(utc-1704067200u)<=2398377599u &&
                (uint32_t)(q->tamper_utc-1704067200u)<=2398377599u && utc<=q->tamper_utc)
                return TL_LOCK_CONFLICT; /* 乱序或同秒不同计数不能静默宣称重复。 */
        }
    }
    /* 解析 4 位原始记录类型并依次执行开锁纪元/计数去重、活动告警去重与门磁稳态去重。 */
    type = ((unsigned)raw[8] | (unsigned)raw[9]<<8)>>1&15;
    if (!(sensor&1) && type>=10 && type<=14 && type!=13 && q->count_epoch_utc &&
        utc && utc<=q->count_epoch_utc) return TL_LOCK_CONFLICT;
    if (!(sensor&1) && type >= 10 && type <= 14 && type != 13 && q->count_known) {
        if (count == q->unlock_count) return 0;
        if ((int32_t)(count-q->unlock_count) <= 0) return TL_LOCK_CONFLICT;
    }
    if (!(sensor&1) && (type == 13 || type == 15) && q->notice_active == type) return 0;
    if ((sensor&1) && !(sensor&2) && q->door_known && q->door == (raw[8]&1)) return 0;
    if (q->count == TL_OUTBOX_LIMIT) return TL_LOCK_FULL;
    /* 组装 96B 持久化原件，捕获入队瞬间的前序门态与前序 UTC 供后续确定性重建 doorChanged。 */
    memset(&e, 0, sizeof(e)); memcpy(e.raw, raw, 16); e.valid = fields;
    e.reserved=q->mixed_models ? 1u : 0u;
    e.flags = (sensor&4)<<2 | (sensor&1) | (sensor&2)<<2 | q->door_known<<1 | q->door<<2; e.previous_utc = q->door_utc;
    /* 一次性分配并固化 4 个 UUIDv7（1 source_id + 3 message_ids），严格检查本条内及全队列不冲突。 */
    for (i = 0; i < 4; ++i) {
        unsigned char *new_id = i ? e.message_ids[i-1] : e.source_id;
        if (next(context, id) || pack_id(id, new_id)) return -1;
        if(tl_uuid_in(new_id,&e,i)) return TL_LOCK_CONFLICT;
        for(j=0;j<q->count;++j) if(tl_uuid_in(new_id,&q->entries[j],4)) return TL_LOCK_CONFLICT;
    }
    q->entries[q->count++] = e;
    /* 同步推进对应类别的持久化去重水位（门态未知 sensor&2 或防拆 sensor&4 不刷新门态基线）。 */
    if (!(sensor&1) && type >= 10 && type <= 14 && type != 13) { q->count_known = 1; q->unlock_count = count; }
    if (!(sensor&1) && (type == 13 || type == 15)) q->notice_active = type;
    if (!(sensor&6) && utc && (!q->door_known || utc >= q->door_utc)) {
        q->door_known = 1; q->door = raw[8]&1; q->door_utc = utc;
    }
    if (sensor==4) { q->tamper_known=1; q->tamper_utc=utc; q->tamper_count=count; }
    if (save(q)) return TL_JOURNAL_IO;
    return 1;
}

/* 清除活动告警去重状态（notice_active 归 0）；若本就为 0 则不触发写页以减少 Flash 磨损。 */
int tl_lock_outbox_idle(tl_lock_outbox *q)
{
    if (!q || !q->ready) return -1;
    if (!q->notice_active) return 0;
    q->notice_active = 0; return save(q);
}

/*
 * 空闲心跳维护：清除 notice_active，并在可信时间（2024～2099）条件下建立首次计数基线，
 * 或在锁控恢复出厂导致计数归零且时间戳严格晚于旧 door_utc 与旧 count_epoch_utc 时重置基线并推进纪元。
 */
int tl_lock_outbox_idle_count(tl_lock_outbox *q,uint32_t count,uint32_t utc)
{
    unsigned changed;
    if (!q || !q->ready || !q->model_version[0]) return -1;
    changed=q->notice_active!=0; q->notice_active=0;
    if (utc>=1704067200u && utc<=4102444799u && (!q->count_known ||
        (!count && q->unlock_count && utc>q->door_utc && utc>q->count_epoch_utc))) {
        if (q->count_known) q->count_epoch_utc=utc;
        q->count_known=1; q->unlock_count=count; changed=1;
    }
    return changed ? save(q) : 0;
}

/* 人工对账推进开锁计数基线：仅允许在 2024～2099 且不早于 door_utc 时保持不变或单步 +1，不删原件也不补造事件。 */
int tl_lock_outbox_reconcile_count(tl_lock_outbox *q,uint32_t count,uint32_t utc)
{
    if(!q || !q->ready || !q->count_known || (uint32_t)(utc-1704067200u)>2398377599u ||
       utc<q->door_utc || (count!=q->unlock_count &&
       (q->unlock_count==0xffffffffu || count!=q->unlock_count+1))) return TL_CTL_CONFLICT;
    if(count==q->unlock_count) return 0;
    q->unlock_count=count; return save(q);
}

/* 按 16 字节 source_id 从主队列移除已确认入库的来源原件并紧缩数组后原子落盘。 */
int tl_lock_outbox_confirm(tl_lock_outbox *q, const unsigned char id[16])
{
    unsigned i;
    if (!q || !q->ready || !id) return -1;
    for (i = 0; i < q->count; ++i) if (!memcmp(q->entries[i].source_id, id, 16)) {
        --q->count; memmove(q->entries+i, q->entries+i+1, (q->count-i)*sizeof(q->entries[0])); return save(q);
    }
    return TL_LOCK_INVALID;
}

/* 确定性 ID 回放上下文：依次提供持久化条目中预分配的 3 个 message_ids，确保任意重发消息 ID 完全不变。 */
typedef struct { const tl_outbox_entry *entry; unsigned index; } ids;
static int saved_id(void *context, char out[37])
{
    ids *source = context;
    if (source->index >= 3) return -1;
    unpack_id(source->entry->message_ids[source->index++], out); return 0;
}

/*
 * 按单条持久化原件和指定物模型版本确定性重建上行 JSON 批次：
 *   - 门态未知（flags&8）或时间戳超出 2024～2099 的条目拒绝正常转换，返回 TL_LOCK_INVALID 交由隔离通道；
 *   - 恢复该条目入队瞬间保存的前序门态（door_known/door/previous_utc）并绑定 saved_id 回放固化 UUIDv7；
 *   - 按 flags 分流至防拆记录、纯门磁传感器或普通 16B 锁控记录编码入口。
 */
int tl_lock_outbox_batch(const tl_outbox_entry *e, const char *version, tl_lock_batch *batch)
{
    tl_lock_uplink converter;
    ids source;
    char id[37];
    if (!e || !version || !batch) return -1;
    memset(batch, 0, sizeof(*batch));
    /* 未校时的锁控可能返回非零默认日期；沿用 2024～2099 可信时间范围。
     * 包括旧页中的异常日期，只隔离不补时间、不删除原来源。 */
    if (e->flags&8 || (uint32_t)(get32(e->raw)-1704067200u)>2398377599u) return TL_LOCK_INVALID;
    source.entry = e; source.index = 0;
    if (tl_lock_uplink_init(&converter, version, saved_id, &source)) return -1;
    converter.door_known = e->flags>>1&1; converter.door = e->flags>>2&1; converter.door_utc = e->previous_utc;
    unpack_id(e->source_id, id);
    if (e->flags&16) return tl_lock_uplink_record(&converter,id,e->raw,16,TL_LOCK_TAMPER_NOTICE,batch);
    if (e->flags&1) return tl_lock_uplink_sensor(&converter, id, get32(e->raw), e->raw[8]&1, batch);
    return tl_lock_uplink_record(&converter, id, e->raw, 16, e->valid, batch);
}

/* 按队列中下标为 index 的条目自身归属的物模型（v5 混合态下 reserved==0 取 legacy_model）重建上行批次。 */
int tl_lock_outbox_source_batch(const tl_lock_outbox *q, unsigned index, tl_lock_batch *batch)
{
    char old[18]; const char *version;
    if(!batch) return TL_LOCK_INVALID;
    memset(batch,0,sizeof(*batch));
    if(!q || !q->ready || index>=q->count || q->entries[index].reserved>(q->mixed_models ? 1u : 0u)) return TL_LOCK_INVALID;
    version=q->model_version;
    if(q->mixed_models && !q->entries[index].reserved) { legacy_text(q->legacy_model,old); version=old; }
    return tl_lock_outbox_batch(&q->entries[index],version,batch);
}

/*
 * 打开并核验指定银行（主/隔离归档/溢出）与主银行 owner 的模型及身份域一致性：
 *   - 若该备用银行处于全新全空状态（generation==0），在内存继承 owner 的模型、身份与混合模型配置；
 *   - 若已有历史代际，则严格比对 model_version、identity_digest、mixed_models 及 legacy_model，不匹配即报冲突。
 * 两阶段搬移依赖此校验：目标提交并读回之后才回收来源；掉电重复按原 ID 和原字节幂等。
 */
static int bank(tl_lock_outbox *out, const tl_journal_storage *storage, const tl_lock_outbox *owner)
{
    if(tl_lock_outbox_open(out,storage)) return TL_JOURNAL_IO;
    if(!out->generation) {
        strcpy(out->model_version,owner->model_version);
        memcpy(out->identity_digest,owner->identity_digest,32);
        out->mixed_models=owner->mixed_models;
        memcpy(out->legacy_model,owner->legacy_model,sizeof(out->legacy_model));
    }
    if(strcmp(out->model_version,owner->model_version) ||
       memcmp(out->identity_digest,owner->identity_digest,32) || out->mixed_models!=owner->mixed_models ||
       (out->mixed_models && memcmp(out->legacy_model,owner->legacy_model,sizeof(out->legacy_model))))
        return TL_LOCK_CONFLICT;
    return 0;
}

/*
 * 只读巡检三银行健康度：依次重读主/归档/溢出三个 Flash 银行并校验身份域一致性，
 * 额外核对主银行 Flash 代际及计数与内存上下文 q 完全一致；全部通过后才原子拷贝发布快照。
 */
int tl_lock_outbox_bank_status(const tl_lock_outbox *q,tl_lock_bank_status result[3])
{
    tl_lock_outbox current;
    tl_lock_bank_status snapshot[3];
    const tl_journal_storage *stores[3];
    unsigned i;
    int status;
    if(!q || !q->ready || !q->reserves_ready || !result) return TL_LOCK_INVALID;
    stores[0]=&q->storage; stores[1]=&q->archive_storage; stores[2]=&q->overflow_storage;
    for(i=0;i<3;++i) {
        status=bank(&current,stores[i],q);
        if(status) return status;
        if(!i && (current.generation!=q->generation || current.count!=q->count)) return TL_LOCK_CONFLICT;
        snapshot[i].count=current.count; snapshot[i].generation=current.generation;
    }
    memcpy(result,snapshot,sizeof(snapshot)); return 0;
}

/*
 * 向目标银行按原件字节追加一条已冻结 UUID 的条目（用于两阶段搬移与早期导入）：
 *   - 若同 source_id 已存在：整条 96B 完全一致则幂等返回 0（容忍两阶段搬移中途断电重放），否则报冲突；
 *   - 若为新条目且未满：追加并同步推进目标银行的开锁计数、门态与防拆去重水位后原子落盘。
 */
static int append_original(tl_lock_outbox *destination, const tl_outbox_entry *entry)
{
    unsigned i,type; uint32_t utc,count;
    for(i=0;i<destination->count;++i) if(!memcmp(destination->entries[i].source_id,entry->source_id,16))
        return memcmp(&destination->entries[i],entry,sizeof(*entry)) ? TL_LOCK_CONFLICT : 0;
    if(destination->count==TL_OUTBOX_LIMIT) return TL_LOCK_FULL;
    destination->entries[destination->count++]=*entry;
    utc=get32(entry->raw); count=get32(entry->raw+4);
    type=((unsigned)entry->raw[8]|(unsigned)entry->raw[9]<<8)>>1&15;
    /* 溢出来源回主队列时同步去重水位，不能在成功回收后把同一开锁计数再造新 ID。 */
    if(!(entry->flags&17) && type>=10 && type<=14 && type!=13 &&
       (!destination->count_known || ((int32_t)(count-destination->unlock_count)>0 && utc>=destination->count_epoch_utc))) {
        destination->count_known=1; destination->unlock_count=count;
    }
    if(!(entry->flags&24) && utc && (!destination->door_known || utc>=destination->door_utc)) {
        destination->door_known=1; destination->door=entry->raw[8]&1; destination->door_utc=utc;
    }
    if((entry->flags&16) && (!destination->tamper_known || get32(entry->raw)>=destination->tamper_utc)) {
        destination->tamper_known=1; destination->tamper_utc=get32(entry->raw);
        destination->tamper_count=get32(entry->raw+4);
    }
    return save(destination);
}

/* 挂载并核验独立隔离归档区（archive）与报警溢出区（overflow）；任一银行身份或页损坏均拒绝接入。 */
int tl_lock_outbox_reserves(tl_lock_outbox *q, const tl_journal_storage *archive,
    const tl_journal_storage *overflow)
{
    tl_lock_outbox temporary;
    if(!q || !q->ready || !archive || !overflow ||
       bank(&temporary,archive,q) || bank(&temporary,overflow,q)) return TL_LOCK_CONFLICT;
    q->archive_storage=*archive; q->overflow_storage=*overflow; q->reserves_ready=1;
    return 0;
}

/*
 * 三银行周期维护（每次调用最多执行一次原子两阶段搬移）：
 *   1) 先扫描主银行中带未知门态（flags&8）或异常时间（超出 2024～2099）的隔离原件，
 *      复制到归档银行并落盘后再从主银行删除；若归档区满则跳过继续尝试溢出回迁；
 *   2) 再在主银行有空槽时，将溢出银行队首高优先记录回迁至主银行并从溢出银行删除。
 */
int tl_lock_outbox_maintenance(tl_lock_outbox *q)
{
    tl_lock_outbox temporary;
    unsigned i;
    int result;
    if(!q || !q->ready || !q->reserves_ready) return TL_LOCK_INVALID;
    /* 未知时间/未知门态是隔离事实，不占正常发送槽；不会改时间或扔掉原件。 */
    for(i=0;i<q->count;++i) if((q->entries[i].flags&8) ||
        (uint32_t)(get32(q->entries[i].raw)-1704067200u)>2398377599u) {
        if((result=bank(&temporary,&q->archive_storage,q))) return result;
        result=append_original(&temporary,&q->entries[i]);
        if(result==TL_LOCK_FULL) continue; /* 隔离区满也不能阻止现有报警溢出记录转回空闲发送槽。 */
        if(result) return result;
        return tl_lock_outbox_confirm(q,q->entries[i].source_id);
    }
    if(q->count==TL_OUTBOX_LIMIT) return 0;
    if((result=bank(&temporary,&q->overflow_storage,q))) return result;
    if(!temporary.count) return 0;
    if((result=append_original(q,&temporary.entries[0]))) return result;
    return tl_lock_outbox_confirm(&temporary,temporary.entries[0].source_id);
}

/*
 * 分级可靠入队入口：
 *   - 关键事件（防拆 sensor==4、门磁边沿 sensor&1、开锁/试错/异常开门 type 10..15）在主队列满时自动回退写入溢出银行；
 *   - 普通属性快照在启用备用银行后禁止占用最后 1 个主队列槽（count >= TL_OUTBOX_LIMIT - 1 直接返回 TL_LOCK_FULL）。
 */
int tl_lock_outbox_push_reliable(tl_lock_outbox *q, const unsigned char raw[16], unsigned fields,
    unsigned sensor, tl_lock_id_provider next, void *context)
{
    tl_lock_outbox temporary;
    unsigned type,critical;
    int result;
    if(!q || !raw) return TL_LOCK_INVALID;
    type=((unsigned)raw[8]|(unsigned)raw[9]<<8)>>1&15;
    critical=sensor==4 || (sensor&1) || (type>=10 && type<=15);
    /* 普通状态不能抢占最后业务槽；报警、开锁记录及门磁边沿均保留溢出机会。 */
    if(q->reserves_ready && !critical && q->count>=TL_OUTBOX_LIMIT-1) return TL_LOCK_FULL;
    result=tl_lock_outbox_push(q,raw,fields,sensor,next,context);
    if(result!=TL_LOCK_FULL || !q->reserves_ready || !critical) return result;
    if((result=bank(&temporary,&q->overflow_storage,q))) return result;
    return tl_lock_outbox_push(&temporary,raw,fields,sensor,next,context);
}

/*
 * 自主启动早期来源导入接口：将带冻结确定性 UUIDv7 的早期原件导入独立归档银行（archive）。
 * 严格校验字段合法性、CRC8、防拆约束、4 个 UUIDv7 规范性与全归档区无碰撞；同源完全一致则幂等返回 1。
 */
int tl_lock_outbox_import_early(tl_lock_outbox *q,const tl_outbox_entry *e){
 tl_lock_outbox target;unsigned i,j;int r;
 if(!q||!q->ready||!q->reserves_ready||!e||e->valid>3||e->reserved||
    (e->flags!=16&&(e->flags&~9u))||e->previous_utc||!record_valid(e->raw))return TL_LOCK_INVALID;
 if(e->flags==16){if(e->valid)return TL_LOCK_INVALID;for(i=8;i<15;i++)if(e->raw[i])return TL_LOCK_INVALID;}
 for(i=0;i<4;i++){const unsigned char *id=i?e->message_ids[i-1]:e->source_id;
  if(id[6]>>4!=7||id[8]>>6!=2||tl_uuid_in(id,e,i))return TL_LOCK_INVALID;
 }
 if((r=bank(&target,&q->archive_storage,q)))return r;
 for(i=0;i<target.count;i++){
  if(!memcmp(target.entries[i].source_id,e->source_id,16))return (memcmp(target.entries[i].raw,e->raw,16)||memcmp(target.entries[i].message_ids,e->message_ids,48)||target.entries[i].flags!=e->flags||target.entries[i].valid!=e->valid||target.entries[i].reserved!=(q->mixed_models?1u:0u))?TL_LOCK_CONFLICT:1;
  for(j=0;j<4;j++){const unsigned char *id=j?e->message_ids[j-1]:e->source_id;if(tl_uuid_in(id,&target.entries[i],4))return TL_LOCK_CONFLICT;}
 }
 /* 混合模型必须显式选当前模型槽（reserved=1），不修改原模型字节。 */
 {tl_outbox_entry copy=*e;copy.reserved=q->mixed_models?1u:0u;r=append_original(&target,&copy);}
 return r?r:1;
}

/* 解析单条原件实际归属的物模型版本文本（v5 混合模型页且 reserved==0 时返回 legacy_model）。 */
static void quarantine_model(const tl_lock_outbox *q,const tl_outbox_entry *e,char out[33]){
 if(q->mixed_models&&!e->reserved)legacy_text(q->legacy_model,out);else strcpy(out,q->model_version);
}

/*
 * 跨三银行轮询挑选下一条待隔离上报原件（27 槽映射：0..8=归档 bank1，9..17=主 bank0，18..26=溢出 bank2）：
 *   - 归档银行（bank=1）内所有原件全部入选；
 *   - 主/溢出银行（bank=0/2）仅筛选无法正常转换的原件（门态未知 flags&8 或时间超出 2024～2099）。
 */
int tl_lock_outbox_quarantine_next(tl_lock_outbox *q,unsigned *cursor,unsigned *which,tl_outbox_entry *entry,char model[33]){
 tl_lock_outbox other;unsigned n,slot,index,b;
 if(!q||!q->ready||!q->reserves_ready||!cursor||!which||!entry||!model)return TL_LOCK_INVALID;
 for(n=0;n<27;n++){
  const tl_lock_outbox *owner;slot=(*cursor+n)%27;index=slot%9;b=slot<9?1:slot<18?0:2;
  if(!b)owner=q;else{if(bank(&other,b==1?&q->archive_storage:&q->overflow_storage,q))return TL_JOURNAL_IO;owner=&other;}
  if(index>=owner->count)continue;
  if(b!=1&&!(owner->entries[index].flags&8)&&(uint32_t)(get32(owner->entries[index].raw)-1704067200u)<=2398377599u)continue;
  *entry=owner->entries[index];quarantine_model(owner,entry,model);*which=b;*cursor=(slot+1)%27;return 1;
 }
 return 0;
}

/*
 * 隔离原件精确确认删除：重读对应银行，核验设备身份、96B 原件逐字节一致、归属模型一致，
 * 且非归档银行条目确实属于隔离原件后才调用 confirm 原子删页；删除主银行（which==0）时保留备用句柄回写 q。
 */
int tl_lock_outbox_quarantine_confirm(tl_lock_outbox *q,unsigned which,const tl_outbox_entry *entry,const char *model,const unsigned char identity[32]){
 tl_lock_outbox target;tl_journal_storage storage;unsigned i;char version[33];int result;
 if(!q||!q->ready||!q->reserves_ready||which>2||!entry||!model||!identity||memcmp(identity,q->identity_digest,32))return TL_LOCK_INVALID;
 storage=which==0?q->storage:which==1?q->archive_storage:q->overflow_storage;
 if(bank(&target,&storage,q))return TL_JOURNAL_IO;
 for(i=0;i<target.count;i++)if(!memcmp(target.entries[i].source_id,entry->source_id,16)){
  quarantine_model(&target,&target.entries[i],version);
  if(memcmp(&target.entries[i],entry,sizeof(*entry))||strcmp(model,version))return TL_LOCK_CONFLICT;
  if(which!=1&&!(entry->flags&8)&&(uint32_t)(get32(entry->raw)-1704067200u)<=2398377599u)return TL_LOCK_CONFLICT;
  result=tl_lock_outbox_confirm(&target,entry->source_id);
  if(!result&&!which){target.archive_storage=q->archive_storage;target.overflow_storage=q->overflow_storage;target.reserves_ready=q->reserves_ready;*q=target;}
  return result;
 }
 return TL_LOCK_INVALID;
}
