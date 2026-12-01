#include "jagonzn_lock_journal.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned char flash[2][1024], baseline[2][1024];
static int budget = -1, fail_read, fail_erase, fail_digest, final_read_failure;
static unsigned writes, erases, emitted;
static tl_lock_journal journal, reopened;
static tl_lock_control control;
static tl_lock_plan plan;
static tl_journal_storage storage;
static const uint64_t NOW = 1791770000123ULL;
static void id(char out[37], unsigned suffix)
{ snprintf(out, 37, "01a12baa-6a7a-7000-8000-%012x", suffix); }
static int read_page(void *unused, unsigned page, unsigned char out[1024])
{
    (void)unused;
    if (fail_read || (final_read_failure && writes >= 2)) return -1;
    assert(page < 2); memcpy(out, flash[page], 1024); return 0;
}
static int erase_page(void *unused, unsigned page)
{
    (void)unused; ++erases; assert(page < 2);
    if (fail_erase) return -1;
    memset(flash[page], 255, 1024); return 0;
}
static int write_page(void *unused, unsigned page, unsigned offset, const unsigned char *data, size_t size)
{
    size_t i;
    (void)unused; assert(page < 2 && offset + size <= 1024); ++writes;
    for (i = 0; i < size; ++i) {
        if (!budget) return -1;
        if (budget > 0) --budget;
        assert((flash[page][offset + i] & data[i]) == data[i]);
        flash[page][offset + i] &= data[i];
    }
    return 0;
}
static int digest(void *unused, const unsigned char *data, size_t size, unsigned char out[32])
{
    static const unsigned char test_key[32] = {1,2,3,4};
    static const char domain[] = "jagonzn-jg-m01-command-journal-v1";
    br_hmac_key_context key;
    br_hmac_context hmac;
    (void)unused;
    if (fail_digest) return -1;
    br_hmac_key_init(&key, &br_sha256_vtable, test_key, sizeof(test_key));
    br_hmac_init(&hmac, &key, 32); br_hmac_update(&hmac, domain, sizeof(domain));
    br_hmac_update(&hmac, data, size); br_hmac_out(&hmac, out); return 0;
}
static int emit(void *unused, const unsigned char *data, size_t size)
{ (void)unused; assert(data && size); ++emitted; return 0; }
static void reset(void)
{
    memset(flash, 255, sizeof(flash)); budget = -1;
    fail_read = fail_erase = fail_digest = final_read_failure = 0; writes = erases = emitted = 0;
    storage.read = read_page; storage.erase = erase_page; storage.write = write_page;
    storage.digest = digest; storage.context = NULL;
    memset(&plan, 0, sizeof(plan)); plan.operation = TL_CTL_OPEN;
    plan.command = 2; plan.size = 2; plan.payload[0] = 1; plan.payload[1] = 1;
    assert(!tl_lock_journal_open(&journal, &storage));
}
int main(void)
{
    char a[37], b[37], c[37];
    unsigned state, before, i;
    uint32_t result;
    unsigned char serial[26], expected[32];
    tl_lock_plan other;
    id(a, 1); id(b, 2); id(c, 3);
    reset(); assert(!journal.count && !erases && !writes);
    assert(tl_lock_journal_find(&journal, a, &plan, &state, &result) == 0);
    assert(!tl_lock_journal_reserve(&journal, a, &plan));
    before = writes; assert(tl_lock_journal_reserve(&journal, a, &plan) == 1 && writes == before);
    assert(!tl_lock_journal_open(&reopened, &storage));
    assert(tl_lock_journal_find(&reopened, a, &plan, &state, &result) == 1 && state == TL_CTL_PENDING);
    other = plan; other.payload[1] = 0;
    assert(tl_lock_journal_reserve(&reopened, a, &other) == TL_CTL_CONFLICT);
    assert(writes == before);
    puts("blank/read-only open/commit/reboot/replay/conflict: PASS");

    assert(!tl_lock_journal_result(&journal, a, TL_CTL_REPORTED, 42));
    before = writes; assert(!tl_lock_journal_result(&journal, a, TL_CTL_REPORTED, 42));
    assert(writes == before && tl_lock_journal_result(&journal, a, TL_CTL_REPORTED, 43) == TL_CTL_CONFLICT);
    assert(!tl_lock_journal_open(&reopened, &storage));
    assert(tl_lock_journal_find(&reopened, a, &plan, &state, &result) == 1 && state == TL_CTL_REPORTED && result == 42);
    assert(tl_lock_journal_result(&reopened, b, TL_CTL_REPORTED, 99) == TL_LOCK_INVALID);
    puts("terminal persistence/idempotency/immutable terminal: PASS");

    reset(); assert(!tl_lock_journal_reserve(&journal, a, &plan)); memcpy(baseline, flash, sizeof(flash));
    for (i = 0; i <= 1024; ++i) {
        memcpy(flash, baseline, sizeof(flash)); budget = -1;
        assert(!tl_lock_journal_open(&journal, &storage)); budget = (int)i;
        result = (uint32_t)tl_lock_journal_reserve(&journal, b, &plan);
        if (i < 1024) assert((int32_t)result == TL_JOURNAL_IO && !journal.ready);
        else assert(!result && journal.ready);
        budget = -1; assert(!tl_lock_journal_open(&reopened, &storage));
        assert(tl_lock_journal_find(&reopened, a, &plan, &state, &result) == 1);
        assert(tl_lock_journal_find(&reopened, b, &plan, &state, &result) == (i == 1024 ? 1 : 0));
    }
    puts("power cut at every program byte retains last committed generation: PASS");

    reset(); fail_erase = 1;
    assert(tl_lock_journal_reserve(&journal, a, &plan) == TL_JOURNAL_IO && !journal.ready);
    assert(!writes);
    reset(); fail_read = 1;
    assert(tl_lock_journal_open(&journal, &storage) == TL_JOURNAL_IO && !journal.ready);
    reset(); fail_digest = 1;
    assert(tl_lock_journal_reserve(&journal, a, &plan) == TL_JOURNAL_IO && !writes && !erases);
    puts("erase/read/key provider failures refuse persistence: PASS");

    reset(); final_read_failure = 1;
    assert(tl_lock_journal_reserve(&journal, a, &plan) == TL_JOURNAL_IO && !journal.ready);
    final_read_failure = 0;
    assert(!tl_lock_journal_open(&reopened, &storage));
    assert(tl_lock_journal_reserve(&reopened, a, &plan) == 1);
    puts("commit succeeded but confirmation lost never permits re-execution: PASS");

    reset(); memset(flash[0], 0, 1024);
    assert(tl_lock_journal_open(&journal, &storage) == TL_JOURNAL_CORRUPT && !journal.ready);
    reset(); assert(!tl_lock_journal_reserve(&journal, a, &plan));
    assert(!tl_lock_journal_reserve(&journal, b, &plan));
    flash[journal.active_page][32] ^= 1;
    assert(!tl_lock_journal_open(&reopened, &storage));
    assert(tl_lock_journal_find(&reopened, a, &plan, &state, &result) == 1);
    assert(!tl_lock_journal_find(&reopened, b, &plan, &state, &result));
    memcpy(flash[0], flash[1], 1024);
    assert(tl_lock_journal_open(&reopened, &storage) == TL_JOURNAL_CORRUPT);
    puts("corrupt pages/checksum/fallback/equal generations refuse ambiguity: PASS");

    reset(); plan.operation = TL_CTL_PASSWORD; plan.command = 17; plan.size = 22;
    memset(plan.payload, 0, 22); plan.payload[0] = 7; plan.payload[1] = 1; plan.payload[2] = 1;
    plan.payload[4] = 4; plan.payload[5] = 0xD2;
    assert(!tl_lock_journal_reserve(&journal, a, &plan));
    serial[0] = 1; serial[1] = TL_CTL_PASSWORD; serial[2] = 17; serial[3] = 22;
    memcpy(serial + 4, plan.payload, 22); assert(!digest(NULL, serial, 26, expected));
    assert(!memcmp(flash[journal.active_page] + 32, expected, 32));
    assert(flash[journal.active_page][72]==TL_CTL_PASSWORD);
    for (i = 76; i < 80; ++i) assert(flash[journal.active_page][i] == 255);
    assert(!tl_lock_journal_open(&reopened, &storage) && tl_lock_journal_reserve(&reopened, a, &plan) == 1);
    puts("password plan stored only as device-keyed digest: PASS");

    reset();
    for (i = 0; i < TL_JOURNAL_LIMIT; ++i) { id(a, i + 1); assert(!tl_lock_journal_reserve(&journal, a, &plan)); }
    id(a, TL_JOURNAL_LIMIT + 1); before = writes;
    assert(tl_lock_journal_reserve(&journal, a, &plan) == TL_LOCK_FULL && writes == before);
    assert(!tl_lock_journal_open(&reopened, &storage) && reopened.count == TL_JOURNAL_LIMIT);
    puts("full journal refuses new actions without eviction: PASS");

    reset(); id(a, 1); id(b, 2); assert(!tl_lock_journal_reserve(&journal, a, &plan));
    budget = 500; tl_lock_control_init(&control, NOW - 10000);
    /* ID的真实时间另行构造，避免把过期拒绝误认作持久失败守卫。 */
    snprintf(b, 37, "%08x-%04x-7000-8000-%012x", (unsigned)((NOW-1) >> 16), (unsigned)((NOW-1) & 65535), 2);
    assert(tl_lock_control_begin(&control, b, &plan, NOW, 10, 42, tl_lock_journal_reserve, emit, &journal) == TL_CTL_PERSIST_FAILED);
    assert(!emitted);
    puts("controller sends no UART frame on interrupted reserve: PASS");
    {
        unsigned cut;
        uint64_t issued,collect_time;
        tl_lock_plan close_plan,open_plan;
        reset(); id(a,1); id(b,2);
        memset(&close_plan,0,sizeof(close_plan)); close_plan.operation=TL_CTL_CLOSE; close_plan.command=2;
        close_plan.size=2; close_plan.payload[0]=1;
        open_plan=close_plan; open_plan.operation=TL_CTL_OPEN; open_plan.payload[1]=1;
        assert(!tl_lock_journal_reserve(&journal,a,&close_plan));
        assert(!tl_lock_journal_reserve(&journal,b,&open_plan));
        assert(!tl_lock_journal_result(&journal,b,TL_CTL_UNKNOWN,0));
        assert(!tl_lock_command_time(a,&issued)); collect_time=issued+30000;
        memcpy(baseline,flash,sizeof(flash));
        for (cut=0;cut<=1024;++cut) {
            memcpy(flash,baseline,sizeof(flash)); budget=-1;
            assert(!tl_lock_journal_open(&journal,&storage)); budget=(int)cut;
            (void)tl_lock_journal_collect(&journal,collect_time); budget=-1;
            assert(!tl_lock_journal_open(&reopened,&storage));
            assert(tl_lock_journal_find(&reopened,b,&open_plan,&state,&result)==1 && state==TL_CTL_UNKNOWN);
            if (reopened.count==1) {
                assert(reopened.rejected_through_ms==collect_time-20000);
                assert(tl_lock_journal_find(&reopened,a,&close_plan,&state,&result)==TL_CTL_EXPIRED);
                assert(tl_lock_journal_reserve(&reopened,a,&close_plan)==TL_CTL_EXPIRED);
            } else assert(reopened.count==2 && tl_lock_journal_find(&reopened,a,&close_plan,&state,&result)==1);
        }
        assert(reopened.count==1);
        before=writes; assert(!tl_lock_journal_collect(&reopened,collect_time-25000) && writes==before);
    }
    puts("journal collection 1025 byte power cuts / unresolved OPEN retained / durable rejection floor / clock rollback no replay: PASS");
    {
        unsigned cut; unsigned char raw_id[16]; uint64_t issued;
        reset(); id(a,1); assert(!tl_lock_journal_reserve(&journal,a,&plan));
        memcpy(raw_id,journal.entries[0].id,16);
        assert(tl_lock_journal_reconcile_open(&journal,raw_id,4)==TL_CTL_CONFLICT);
        assert(!tl_lock_journal_result(&journal,a,TL_CTL_UNKNOWN,0));
        assert(tl_lock_journal_result(&journal,a,TL_CTL_RECONCILED,4)==TL_LOCK_INVALID);
        memcpy(baseline,flash,sizeof(flash));
        for(cut=0;cut<=1024;++cut) {
            memcpy(flash,baseline,sizeof(flash)); budget=-1;
            assert(!tl_lock_journal_open(&journal,&storage)); budget=(int)cut;
            (void)tl_lock_journal_reconcile_open(&journal,raw_id,4); budget=-1;
            assert(!tl_lock_journal_open(&reopened,&storage));
            assert(tl_lock_journal_find(&reopened,a,&plan,&state,&result)==1);
            assert(state==TL_CTL_UNKNOWN || (state==TL_CTL_RECONCILED && result==4));
            assert(state!=TL_CTL_REPORTED && tl_lock_journal_reserve(&reopened,a,&plan)==1);
        }
        assert(state==TL_CTL_RECONCILED);
        assert(tl_lock_journal_reconcile_open(&reopened,raw_id,4)==TL_CTL_CONFLICT);
        assert(!tl_lock_command_time(a,&issued));
        assert(!tl_lock_journal_collect(&reopened,issued+30000) && !reopened.count);
        assert(tl_lock_journal_reserve(&reopened,a,&plan)==TL_CTL_EXPIRED);
    }
    puts("operator reconciliation 1025 byte power cuts / UNKNOWN or non-success RECONCILED only / ordinary result path forbidden / collection retains rejection floor: PASS");
    return 0;
}
