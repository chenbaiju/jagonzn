/*
 * 文件实现概述：L2A 层锁具控制命令双页 Flash 持久化日志实现。
 * 单页 1024 字节物理布局（小端序，未用区域填充 Flash 擦除态 0xFF）：
 * - [0..3]    ：页头魔数 0x314A4C54u（小端 ASCII "TLJ1"）。
 * - [4..7]    ：单调代次 generation（>=1，uint32 回绕到 0 时跳过 0 置 1）。
 * - [8..11]   ：有效条目数 count（0..15）。
 * - [12..15]  ：格式版本号 3。
 * - [16..975] ：最多 15 个 64 字节条目槽（偏移 16 + i*64）：
 *               +0..15  UUIDv7 原始 16 字节；+16..47 32B 域隔离 HMAC 计划指纹；
 *               +48..51 state；+52..55 result；+56..59 operation；+60..63 保留 0xFF。
 * - [976..983]：保留 0xFF。
 * - [984..991]：rejected_through_ms（uint64 小端，已回收命令的耐久拒绝时间下界）。
 * - [992..1015]：保留 0xFF。
 * - [1016..1019]：前 1016 字节的 IEEE 802.3 CRC-32 校验值。
 * - [1020..1023]：提交标记魔数 0x434A4C54u（小端 ASCII "TLJC"），必须最后独立写入。
 * 核心掉电与安全保障：
 * - 双页乒乓写（active_page ^ 1）：先写前 1020 字节数据+CRC 并全量读回校验，再写 4 字节
 *   提交标记并二次全量读回校验；写期任一失败立即置 ready=0 冻结本周期新动作。
 * - 敏感计划（含 PIN/卡号）只在栈上序列化并计算域隔离 HMAC 指纹，计算后立即 volatile 清零。
 */
#include "jagonzn_lock_journal.h"
#include <string.h>
#include "jagonzn_format.h"

/* 从小端 4 字节序列读取无符号 32 位整数。 */
static uint32_t get32(const unsigned char *p)
{ return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* 将无符号 32 位整数按小端序写入 4 字节缓冲区。 */
static void put32(unsigned char *p, uint32_t n)
{ unsigned i; for (i = 0; i < 4; ++i) p[i] = (unsigned char)(n >> (i * 8)); }

/* 计算标准 IEEE 802.3 CRC-32（多项式反射 0xEDB88320）；共享 ABI 构建时复用 Boot 实现。 */
static uint32_t crc32(const unsigned char *p, size_t size)
{
#if defined(TL_NATIVE_V2_SHARED_ABI)
    extern uint32_t tl_upgrade_crc32(const unsigned char *,size_t);
    return tl_upgrade_crc32(p,size);
#else
    uint32_t crc = 0xFFFFFFFFu;
    unsigned i;
    while (size--) { crc ^= *p++; for (i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0); }
    return ~crc;
#endif
}

/* 解析 36 字符规范 UUIDv7 文本为 16 字节原始二进制标识。 */
static int identity(const char *id, unsigned char raw[16])
{ return tl_uuid7_parse(id, raw, NULL); }

/*
 * 计算命令计划的 32 字节域隔离 HMAC 指纹：
 * 将 [版本字节 1, operation, command, size, payload[0..size-1]] 拼接后送入 digest 回调，
 * 返回前强制以 volatile 清零临时字节缓冲，避免密码/卡号明文残留在栈帧中。
 */
static int fingerprint(tl_lock_journal *journal, const tl_lock_plan *plan, unsigned char out[32])
{
    unsigned char bytes[26];
    if (!journal || !journal->ready || !plan || plan->operation >= TL_CTL_OPERATION_COUNT ||
        !plan->command || plan->command > 255 || !plan->size || plan->size > 22) return TL_LOCK_INVALID;
    /* 字节 0 为计划序列化版本（1），与操作码、UART 命令码、长度及完整载荷共同绑定。 */
    bytes[0] = 1; bytes[1] = (unsigned char)plan->operation;
    bytes[2] = (unsigned char)plan->command; bytes[3] = (unsigned char)plan->size;
    memcpy(bytes + 4, plan->payload, plan->size);
    {
    int failed = journal->storage.digest(journal->storage.context, bytes, plan->size + 4, out);
    /* volatile覆盖临时秘密；HMAC提供方另负责清理内部密钥工作区。 */
    { volatile unsigned char *p = bytes; unsigned i; for (i = 0; i < sizeof(bytes); ++i) p[i] = 0; }
    return failed ? TL_JOURNAL_IO : 0;
    }
}

/*
 * 校验单个 1024 字节日志页的完整性与业务不变量：
 * 1. 页头魔数 "TLJ1"（0x314A4C54）、提交标记 "TLJC"（0x434A4C54）、CRC-32 与格式版本 3；
 * 2. 条目数不超过 15 且代次号非 0；
 * 3. 逐条验证状态值合法性、操作码合法性、UUIDv7 版本号(7)与 RFC 4122 变体(2)、
 *    TL_CTL_RECONCILED 仅用于 TL_CTL_OPEN，以及页内不存在重复的 16 字节命令 ID。
 */
#if !defined(TL_NATIVE_V2_SHARED_ABI) || defined(TL_BOOT_SHARED_VALIDATORS)
int tl_lock_journal_page_valid(const unsigned char *page)
{
    unsigned count, i, j;
    if (get32(page) != 0x314A4C54u || get32(page + 1020) != 0x434A4C54u ||
        get32(page + 1016) != crc32(page, 1016) || get32(page + 12) != 3) return 0;
    count = get32(page + 8);
    if (count > TL_JOURNAL_LIMIT || !get32(page + 4)) return 0;
    for (i = 0; i < count; ++i) {
        const unsigned char *entry = page + 16 + i * 64;
        /* 状态只允许 0..TL_CTL_NOT_SENT(3) 或 TL_CTL_RECONCILED(5)；验证 UUIDv7 版本与变体位。 */
        if ((get32(entry + 48) > TL_CTL_NOT_SENT && get32(entry+48)!=TL_CTL_RECONCILED) || get32(entry+56) >= TL_CTL_OPERATION_COUNT ||
            entry[6] >> 4 != 7 || entry[8] >> 6 != 2) return 0;
        /* 人工对账终态只适用于开锁命令，其他操作出现该状态视为页面损坏。 */
        if(get32(entry+48)==TL_CTL_RECONCILED && get32(entry+56)!=TL_CTL_OPEN) return 0;
        /* 页内禁止存在相同命令 ID 的重复槽位。 */
        for (j = 0; j < i; ++j) if (!memcmp(entry, page + 16 + j * 64, 16)) return 0;
    }
    return 1;
}
#endif

/*
 * 只读打开双页日志并恢复内存镜像：
 * - 两页均无效：仅当两页 2048 字节全为擦除态 0xFF 时接受为干净初态（active_page 置 1，
 *   令首次 save 写入页 0）；若残留任意非 0xFF 脏数据则返回 TL_JOURNAL_CORRUPT。
 * - 两页均有效：用无符号模 2^32 差值判定较新代次；若两页代次相等或恰好相差半周（0x80000000）
 *   则无法判别新旧，返回 TL_JOURNAL_CORRUPT。
 * - 单页有效：直接从该有效页恢复代次、条目列表与 rejected_through_ms。
 */
int tl_lock_journal_open(tl_lock_journal *journal, const tl_journal_storage *storage)
{
    unsigned char pages[2][TL_JOURNAL_PAGE_BYTES];
    unsigned i, selected = 0, valid[2], blank = 1;
    const unsigned char *page;
    uint32_t first, second;
    if (!journal || !storage || !storage->read || !storage->erase || !storage->write || !storage->digest) return TL_LOCK_INVALID;
    memset(journal, 0, sizeof(*journal)); journal->storage = *storage;
    if (storage->read(storage->context, 0, pages[0]) || storage->read(storage->context, 1, pages[1])) return TL_JOURNAL_IO;
    valid[0] = (unsigned)tl_lock_journal_page_valid(pages[0]); valid[1] = (unsigned)tl_lock_journal_page_valid(pages[1]);
    if (!valid[0] && !valid[1]) {
        /* 仅全擦除态允许视为首次初始化；存在未提交/损坏残片时不静默擦除，交由上层处置。 */
        for (i = 0; i < sizeof(pages); ++i) if (((unsigned char *)pages)[i] != 255) blank = 0;
        if (!blank) return TL_JOURNAL_CORRUPT;
        journal->ready = 1; journal->active_page = 1; return 0;
    }
    if (valid[0] && valid[1]) {
        first = get32(pages[0] + 4); second = get32(pages[1] + 4);
        /* 相等或半周差存在序关系歧义，判定损坏。 */
        if (first == second || (uint32_t)(first - second) == 0x80000000u) return TL_JOURNAL_CORRUPT;
        selected = (uint32_t)(second - first) < 0x80000000u ? 1 : 0;
    } else selected = valid[1] ? 1 : 0;
    page = pages[selected]; journal->generation = get32(page + 4); journal->count = get32(page + 8);
    journal->rejected_through_ms=(uint64_t)get32(page+984)|((uint64_t)get32(page+988)<<32);
    journal->active_page = selected; journal->ready = 1;
    for (i = 0; i < journal->count; ++i) {
        memcpy(journal->entries[i].id, page + 16 + i * 64, 16);
        memcpy(journal->entries[i].digest, page + 32 + i * 64, 32);
        journal->entries[i].state = get32(page + 64 + i * 64);
        journal->entries[i].result = get32(page + 68 + i * 64);
        journal->entries[i].operation = get32(page + 72 + i * 64);
    }
    return 0;
}

/*
 * 双页乒乓原子提交实现：
 * 1. 选择非活动页 target = active_page ^ 1，代次加 1（跳过 0）；
 * 2. 在栈缓冲构造完整 1024 字节页镜像（未用区保持 0xFF，计算前 1016B CRC-32）；
 * 3. 擦除 target -> 先写前 1020 字节（不含提交标记）-> 读回全量比对前 1020 字节；
 * 4. 再写末尾 4 字节提交标记 "TLJC" -> 二次读回全量比对 1024 字节；
 * 5. 任一步失败立即置 ready=0 熔断并返回 TL_JOURNAL_IO，避免与潜在已提交 Flash 状态分叉。
 */
static int save(tl_lock_journal *journal)
{
    unsigned char page[1024], verify[1024];
    unsigned i, target = journal->active_page ^ 1;
    uint32_t generation = journal->generation + 1;
    if (!generation) generation = 1;
    memset(page, 255, sizeof(page)); put32(page, 0x314A4C54u); put32(page + 4, generation);
    put32(page + 8, journal->count); put32(page + 12, 3);
    put32(page+984,(uint32_t)journal->rejected_through_ms); put32(page+988,(uint32_t)(journal->rejected_through_ms>>32));
    for (i = 0; i < journal->count; ++i) {
        memcpy(page + 16 + i * 64, journal->entries[i].id, 16);
        memcpy(page + 32 + i * 64, journal->entries[i].digest, 32);
        put32(page + 64 + i * 64, journal->entries[i].state);
        put32(page + 68 + i * 64, journal->entries[i].result);
        put32(page + 72 + i * 64, journal->entries[i].operation);
    }
    put32(page + 1016, crc32(page, 1016)); put32(page + 1020, 0x434A4C54u);
    /* 两阶段写入：先数据+CRC 读回确认，最后独立写 4 字节提交标记并二次读回确认。 */
    if (journal->storage.erase(journal->storage.context, target) ||
        journal->storage.write(journal->storage.context, target, 0, page, 1020) ||
        journal->storage.read(journal->storage.context, target, verify) || memcmp(page, verify, 1020) ||
        journal->storage.write(journal->storage.context, target, 1020, page + 1020, 4) ||
        journal->storage.read(journal->storage.context, target, verify) || memcmp(page, verify, 1024)) {
        /* 写后返回错误可能已经提交；停止本启动周期新动作，不能在旧RAM视图上再写。 */
        journal->ready = 0; return TL_JOURNAL_IO;
    }
    journal->active_page = target; journal->generation = generation; return 0;
}

/*
 * 检索命令 ID 是否已登记并校验计划一致性：
 * - 命中同 ID 时采用无提前退出的按字节异或累计比对 32B 指纹，不一致或操作码不同报 TL_CTL_CONFLICT；
 * - 未命中时校验 UUIDv7 时间戳是否落入已回收下界（<= rejected_through_ms），落入则报 TL_CTL_EXPIRED。
 */
int tl_lock_journal_find(tl_lock_journal *journal, const char *id, const tl_lock_plan *plan,
                         unsigned *state, uint32_t *result)
{
    unsigned char raw[16], digest[32];
    unsigned i, different = 0;
    int error;
    if (!state || !result || identity(id, raw)) return TL_LOCK_INVALID;
    error = fingerprint(journal, plan, digest); if (error) return error;
    for (i = 0; i < journal->count; ++i) if (!memcmp(raw, journal->entries[i].id, 16)) {
        unsigned j;
        /* 常量时间累计比较 32 字节 HMAC 指纹，避免提前返回泄露字节级差异。 */
        for (j = 0; j < 32; ++j) different |= digest[j] ^ journal->entries[i].digest[j];
        if (different || journal->entries[i].operation != plan->operation) return TL_CTL_CONFLICT;
        *state = journal->entries[i].state; *result = journal->entries[i].result; return 1;
    }
    {
        uint64_t issued;
        /* 未命中内存日志但早于已回收时间下界的旧 ID 永久判过期，防止回收后被重放。 */
        if (tl_lock_command_time(id,&issued) || issued<=journal->rejected_through_ms) return TL_CTL_EXPIRED;
    }
    return 0;
}

/*
 * 回收已超过 20 秒新鲜窗口（大于控制层 15 秒执行窗）的旧条目，并推进持久时间下界：
 * - 仅当 cutoff = now - 20000 严格前进且至少有一条可回收条目时才触发 Flash 写入；
 * - 处于 PENDING 或 UNKNOWN 的 TL_CTL_OPEN 永不自动回收，必须留待人工对账或终态落盘。
 */
int tl_lock_journal_collect(tl_lock_journal *journal,uint64_t now)
{
    unsigned i,j,kept=0;
    uint64_t cutoff,time;
    /* 限制当前时间处于 [2024-01-01T00:00:00Z, 2099-12-31T23:59:59.999Z]，防异常时钟破坏下界。 */
    if (!journal || !journal->ready || now<1704067200000ULL || now>4102444799999ULL) return TL_LOCK_INVALID;
    cutoff=now-20000;
    /* 拒绝下界只允许单调前进，避免时钟回拨导致下界倒退。 */
    if (cutoff<=journal->rejected_through_ms) return 0;
    for (i=0;i<journal->count;++i) {
        tl_journal_entry *e=journal->entries+i;
        /* 从 UUIDv7 前 6 字节（48 位大端毫秒时间戳）还原命令签发时间。 */
        time=0; for (j=0;j<6;++j) time=(time<<8)|e->id[j];
        /* 未超过回收线，或属于未决开锁（PENDING/UNKNOWN OPEN）的条目必须保留。 */
        if (time>cutoff || (e->operation==TL_CTL_OPEN && (e->state==TL_CTL_PENDING || e->state==TL_CTL_UNKNOWN)))
            journal->entries[kept++]=*e;
    }
    if (kept==journal->count) return 0;
    journal->count=kept; journal->rejected_through_ms=cutoff;
    return save(journal);
}

/*
 * 写串口前持久登记新命令（初始 state = TL_CTL_PENDING = 0）：
 * 先经 tl_lock_journal_find 检查重复/冲突/过期，未命中且有空槽时追加条目并同步落盘。
 */
int tl_lock_journal_reserve(void *context, const char *id, const tl_lock_plan *plan)
{
    tl_lock_journal *journal = context;
    unsigned state;
    uint32_t result;
    tl_journal_entry entry;
    int found = tl_lock_journal_find(journal, id, plan, &state, &result);
    if (found) return found;
    if (journal->count == TL_JOURNAL_LIMIT) return TL_LOCK_FULL;
    memset(&entry, 0, sizeof(entry));
    entry.operation = plan->operation;
    if (identity(id, entry.id) || fingerprint(journal, plan, entry.digest)) return TL_JOURNAL_IO;
    journal->entries[journal->count++] = entry;
    return save(journal);
}

/*
 * 将日志中既有的 PENDING 条目单调写入终态（REPORTED / UNKNOWN / NOT_SENT）：
 * - 已处于非 PENDING 终态时，同状态同结果幂等返回 0，否则报 TL_CTL_CONFLICT；
 * - 禁止把 PENDING 重复写成 PENDING；状态变更后立即触发双页原子落盘。
 */
int tl_lock_journal_result(tl_lock_journal *journal, const char *id, unsigned state, uint32_t result)
{
    unsigned char raw[16];
    unsigned i;
    if (!journal || !journal->ready || state > TL_CTL_NOT_SENT || identity(id, raw)) return TL_LOCK_INVALID;
    for (i = 0; i < journal->count; ++i) if (!memcmp(raw, journal->entries[i].id, 16)) {
        tl_journal_entry *entry = &journal->entries[i];
        if (entry->state != TL_CTL_PENDING)
            return entry->state == state && entry->result == result ? 0 : TL_CTL_CONFLICT;
        if (state == TL_CTL_PENDING) return TL_CTL_CONFLICT;
        entry->state = state; entry->result = result; return save(journal);
    }
    return TL_LOCK_INVALID;
}

/*
 * PC 人工对账入口：严格限定目标条目必须是 TL_CTL_OPEN 且处于 TL_CTL_UNKNOWN，
 * 将其转为非成功的 TL_CTL_RECONCILED 终态并记录对账计数值后落盘，原 ID 仍留存防重执行。
 */
int tl_lock_journal_reconcile_open(tl_lock_journal *j,const unsigned char id[16],uint32_t count)
{
    unsigned i;
    if(!j || !j->ready || !id) return TL_LOCK_INVALID;
    for(i=0;i<j->count;++i) if(!memcmp(j->entries[i].id,id,16)) {
        if(j->entries[i].operation!=TL_CTL_OPEN || j->entries[i].state!=TL_CTL_UNKNOWN) return TL_CTL_CONFLICT;
        j->entries[i].state=TL_CTL_RECONCILED; j->entries[i].result=count; return save(j);
    }
    return TL_LOCK_INVALID;
}
