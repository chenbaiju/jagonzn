#include "jagonzn_lock_runtime.h"
#include "jagonzn_lock_seal.h"
#include "jagonzn_quarantine.h"
#include "jagonzn_client.h"
#include "jagonzn_format.h"
#include "bearssl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct { unsigned char pages[2][1024]; int remaining, fail_read; } memory;
static memory journal_memory, queue_memory;
static tl_lock_runtime runtime;
static tl_runtime_features features;
static uint64_t now = 1791770000000ULL;
static uint32_t tick = 1000;
static unsigned id_counter, sends, published, pending, completed, fail_send;
static unsigned char last_wire[287];
static size_t last_size;
static tl_lock_message last_message;
static uint64_t erase_delay;
static char completed_id[37], completed_output[48];
static int read_page(void *context, unsigned page, unsigned char out[1024])
{ memory *m = context; if (page > 1 || m->fail_read) return -1; memcpy(out, m->pages[page], 1024); return 0; }
static int erase_page(void *context, unsigned page)
{ memory *m = context; if (page > 1) return -1; now += erase_delay; memset(m->pages[page], 255, 1024); return 0; }
static int write_page(void *context, unsigned page, unsigned offset, const unsigned char *data, size_t size)
{
    memory *m = context; size_t i;
    if (page > 1 || offset > 1024 || size > 1024-offset) return -1;
    for (i = 0; i < size; ++i) {
        if (m->remaining == 0) return -1;
        if (m->remaining > 0) --m->remaining;
        assert((m->pages[page][offset+i]&data[i]) == data[i]); m->pages[page][offset+i] = data[i];
    }
    return 0;
}
int tl_client_journal_digest(void *unused, const unsigned char *bytes, size_t size, unsigned char out[32])
{
    br_hmac_key_context key; br_hmac_context mac; (void)unused;
    br_hmac_key_init(&key, &br_sha256_vtable, "synthetic-key-only", 18); br_hmac_init(&mac, &key, 32);
    br_hmac_update(&mac, bytes, size); br_hmac_out(&mac, out); return 0;
}
int tl_client_next_id(void *unused, char out[37])
{ (void)unused; snprintf(out, 37, "%08x-%04x-7000-8000-%012x", (unsigned)(now>>16), (unsigned)(now&65535), ++id_counter); return 0; }
int tl_client_submit_lock(const tl_lock_message *message)
{ if (pending) return 0; last_message = *message; ++published; pending = 1; return 1; }
int tl_client_query_receipt(const char *id, const char *version, unsigned kind) { (void)id; (void)version; (void)kind; return 1; }
int tl_client_lock_pending(void) { return (int)pending; }
#ifdef TL_STORAGE_DIAGNOSTICS
int tl_client_is_online(void) { return 1; }
int tl_client_boot_id(unsigned char out[16])
{ memset(out,0x23,16);out[6]=0x43;out[8]=0x83;return 0; }
#endif
int tl_client_complete_command(const char *id, const char *output, uint32_t ticks)
{ assert(id && output && ticks); strcpy(completed_id,id); strcpy(completed_output,output); ++completed; return 1; }
static unsigned unknown_reports;
static char unknown_id[37];
int tl_client_unknown_command(const char *id, uint32_t ticks)
{ assert(id && ticks); strcpy(unknown_id,id); ++unknown_reports; return 1; }
static uint64_t clock_source(void *unused, uint32_t *ticks)
{ (void)unused; *ticks = tick; return now; }
static int emit(void *unused, const unsigned char *data, size_t size)
{ (void)unused; assert(size <= sizeof(last_wire)); memcpy(last_wire, data, size); last_size = size; ++sends; return fail_send ? -1 : 0; }
static void boot(unsigned clear)
{
    tl_journal_storage js = {read_page, erase_page, write_page, tl_client_journal_digest, &journal_memory};
    tl_journal_storage qs = {read_page, erase_page, write_page, NULL, &queue_memory};
    if (clear) { memset(&journal_memory, 255, sizeof(journal_memory)); memset(&queue_memory, 255, sizeof(queue_memory));
        journal_memory.remaining = queue_memory.remaining = -1; journal_memory.fail_read = queue_memory.fail_read = 0;
        sends = published = pending = completed = fail_send = 0; unknown_reports=0; erase_delay = 0; }
    memset(&features, 0, sizeof(features)); features.ready = TL_RUNTIME_FEATURE_READY; features.version = 1;
    features.owned_pages = 0x544C5034u; strcpy(features.model_version, "1.2.0");
    features.protocol.verified_operations = 0;
    features.protocol.delay_min = 1; features.protocol.delay_max = 60;
    features.protocol.buzzer_values = 3; features.protocol.voices[1] = 8;
    assert(!tl_lock_runtime_init(&runtime, &features, &js, &qs, clock_source, emit, NULL));
    assert((runtime.features.protocol.verified_operations & ((1u<<TL_CTL_OPERATION_COUNT)-1)) ==
        ((1u<<TL_CTL_OPERATION_COUNT)-1));
    assert(runtime.features.protocol.verified_operations & TL_CTL_TAMPER_NOTICE);
    /* 下方向量还覆盖严格远程Path协议；默认JG-M01兼容路径在专属用例中独立验证。 */
    runtime.features.protocol.verified_operations &= ~TL_CTL_LEGACY_REMOTE_IDLE;
    now += 100; tick += 100;
}
static tl_uart_frame heartbeat(unsigned path, unsigned occurred, uint32_t count)
{
    tl_uart_frame frame; unsigned i; uint32_t utc = (uint32_t)(now/1000);
    memset(&frame, 0, sizeof(frame)); frame.command = 1; frame.size = 22;
    for (i = 0; i < 4; ++i) { frame.payload[i] = (unsigned char)(count>>(8*i)); frame.payload[i+4] = (unsigned char)(utc>>(8*i)); }
    frame.payload[9] = (unsigned char)(path|occurred<<4); frame.payload[10] = 9; frame.payload[21] = 21; return frame;
}
static int command(tl_command_cache *cache, const char *id, const char *key, const char *input)
{
    char topic[200], json[512];
    snprintf(topic, sizeof(topic), "tc/v1/project/device/down/command/%s", id);
    snprintf(json, sizeof(json), "{\"targetDeviceKey\":\"device\",\"commandKey\":\"%s\",\"input\":%s,\"attempt\":1}", key, input);
    return tl_command_dispatch(cache, "project", "device", topic, json, strlen(json), 1, 0,
        "2026-10-12T00:00:00Z", tl_client_next_id, &runtime, tl_client_journal_digest, tl_lock_runtime_command);
}
static void drain(void)
{
    unsigned i;
    for (i = 0; i < 100; ++i) { tl_lock_runtime_poll(&runtime, tick, 1, 0); pending = 0; ++tick; ++now; }
}
static void seal(const char *id, const char *name, unsigned type, unsigned char out[50])
{
    br_aes_ct_ctr_keys aes; br_gcm_context gcm; unsigned char key[32], data[22] = {9,1,0,1,0xE2,0x40,0,0,0,0,23,59};
    static const unsigned char domain[] = "sealed-user-key/v1";
    unsigned i;
    data[2] = (unsigned char)type;
    assert(!tl_client_journal_digest(NULL, domain, sizeof(domain)-1, key));
    for (i = 0; i < 12; ++i) out[i] = (unsigned char)(i+1);
    memcpy(out+12, data, 22); br_aes_ct_ctr_init(&aes, key, 32); br_gcm_init(&gcm, &aes.vtable, br_ghash_ctmul32);
    br_gcm_reset(&gcm, out, 12); br_gcm_aad_inject(&gcm, "Jagonzn/JG-M01/user/v1", sizeof("Jagonzn/JG-M01/user/v1")-1);
    br_gcm_aad_inject(&gcm, id, 36); br_gcm_aad_inject(&gcm, name, strlen(name));
    br_gcm_flip(&gcm); br_gcm_run(&gcm, 1, out+12, 22); br_gcm_get_tag(&gcm, out+34);
}
static void remote_commit_cuts(void)
{
    unsigned page, cut, i;
    for (page = 0; page < 2; ++page) for (cut = 0; cut <= 1024; ++cut) {
        tl_uart_frame frame;
        tl_command_cache cache;
        tl_outbox_entry originals[2];
        char id[37];
        now = 1792065340349ULL; boot(1); tl_command_init(&cache);
        runtime.features.protocol.verified_operations |= TL_CTL_LEGACY_REMOTE_IDLE;
        frame = heartbeat(0,0,3);
        assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
        tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1 && sends==1);
        frame.command=0xA2; frame.size=1; frame.payload[0]=0;
        assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
        tick+=1000; now+=1000; frame=heartbeat(0,0,4);
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        assert(runtime.outbox.count==2);
        memcpy(originals,runtime.outbox.entries,sizeof(originals));
        if (page) journal_memory.remaining=(int)cut;
        else queue_memory.remaining=(int)cut;
        tick+=1000; now+=1000; frame=heartbeat(0,0,4);
        tl_lock_runtime_frame(&runtime,&frame,tick,1,0);
        assert(completed==(cut==1024));
        queue_memory.remaining=journal_memory.remaining=-1;
        boot(0); tl_command_init(&cache);
        assert(runtime.outbox.count==(page || cut==1024 ? 3u : 2u));
        for (i=0;i<2;++i) assert(!memcmp(originals+i,runtime.outbox.entries+i,sizeof(originals[i])));
        assert(runtime.unresolved_open==(cut!=1024));
        assert(command(&cache,id,"openLock","{}")==1 && sends==1);
        assert(strstr(cache.replies[0].json,cut==1024 ? "SUCCESS" : "ACK"));
        if (page || cut==1024) {
            tl_lock_batch batch;
            assert(tl_lock_outbox_batch(&runtime.outbox.entries[2],"1.2.0",&batch)==2);
            assert(strstr(batch.messages[1].json,"REMOTE"));
        }
    }
    puts("remote source and command commit: 2050 byte cuts / prior sources unchanged / no SUCCESS before both commits / reboot no UART reissue: PASS");
}
static void confirmation_cuts(void)
{
    unsigned target, cut, i, j;
    memory saved;
    tl_outbox_entry originals[3];
    tl_journal_storage storage={read_page,erase_page,write_page,NULL,&queue_memory};
    tl_lock_outbox q, recovered;
    tl_uart_frame frame;
    boot(1);
    for (i=0;i<3;++i) {
        frame=heartbeat(3,1,i+1);
        assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1);
    }
    saved=queue_memory; memcpy(originals,runtime.outbox.entries,sizeof(originals));
    for (target=0;target<3;++target) for (cut=0;cut<=1024;++cut) {
        queue_memory=saved; assert(!tl_lock_outbox_open(&q,&storage));
        queue_memory.remaining=(int)cut;
        assert(tl_lock_outbox_confirm(&q,originals[target].source_id)==(cut==1024 ? 0 : TL_JOURNAL_IO));
        queue_memory.remaining=-1; assert(!tl_lock_outbox_open(&recovered,&storage));
        assert(recovered.count==(cut==1024 ? 2u : 3u));
        for (i=0,j=0;i<3;++i) {
            if (cut==1024 && i==target) continue;
            assert(!memcmp(originals+i,recovered.entries+j++,sizeof(originals[i])));
        }
        assert(recovered.unlock_count==3);
    }
    puts("confirmation first/middle/last: 3075 byte cuts / only durably confirmed source removed / remaining IDs and raw bytes unchanged: PASS");
}
static uint32_t model_crc(const unsigned char *p)
{
    uint32_t value=0xffffffffu; unsigned i,j;
    for(i=0;i<1016;++i) { value^=p[i]; for(j=0;j<8;++j) value=(value>>1)^((value&1) ? 0xedb88320u : 0); }
    return ~value;
}
static void model_migration(const char *output)
{
    tl_journal_storage qs={read_page,erase_page,write_page,NULL,&queue_memory};
    tl_journal_storage js={read_page,erase_page,write_page,tl_client_journal_digest,&journal_memory};
    tl_lock_outbox q,recovered;
    tl_lock_batch old,batch;
    tl_outbox_entry original;
    tl_uart_frame f;
    memory saved,unchanged_journal;
    unsigned format,swap,cut,i;
    uint32_t crc;
    for(format=3;format<=4;++format) {
        boot(1); runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
        f=heartbeat(format==4 ? 8 : 3,1,10);
        assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1);
        original=runtime.outbox.entries[0];
        assert(tl_lock_outbox_source_batch(&runtime.outbox,0,&old)>0);
        saved=queue_memory; unchanged_journal=journal_memory;
        /* 普通置备不得隐式迁移或先重标模型。 */
        strcpy(features.model_version,"1.3.0");
        assert(tl_lock_runtime_init(&runtime,&features,&js,&qs,clock_source,emit,NULL)<0);
        assert(!memcmp(&saved,&queue_memory,sizeof(saved)));
        for(swap=0;swap<2;++swap) for(cut=0;cut<=1024;++cut) {
            queue_memory=saved;
            if(swap) {
                unsigned char temporary[1024];
                memcpy(temporary,queue_memory.pages[0],1024);
                memcpy(queue_memory.pages[0],queue_memory.pages[1],1024);
                memcpy(queue_memory.pages[1],temporary,1024);
            }
            assert(!tl_lock_outbox_open(&q,&qs)); queue_memory.remaining=(int)cut;
            assert(tl_lock_outbox_migrate_model(&q,"1.3.0",q.generation)==(cut==1024 ? 0 : TL_JOURNAL_IO));
            queue_memory.remaining=-1; assert(!tl_lock_outbox_open(&recovered,&qs));
            assert(recovered.mixed_models==(cut==1024 ? 1u : 0u));
            assert(recovered.count==1 && !memcmp(&original,recovered.entries,sizeof(original)));
            assert(!strcmp(recovered.model_version,cut==1024 ? "1.3.0" : "1.2.0"));
            assert(tl_lock_outbox_source_batch(&recovered,0,&batch)>0 && !memcmp(&old,&batch,sizeof(old)));
            assert(recovered.tamper_known==(format==4 ? 1u : 0u));
        }
        queue_memory=saved; assert(!tl_lock_outbox_open(&q,&qs));
        assert(tl_lock_outbox_migrate_model(&q,"1.3.0",q.generation-1)==TL_LOCK_CONFLICT);
        assert(tl_lock_outbox_migrate_model(&q,"01.3.0",q.generation)==TL_LOCK_INVALID);
        assert(!memcmp(&saved,&queue_memory,sizeof(saved)));
        assert(!tl_lock_outbox_migrate_model(&q,"1.3.0",q.generation));
        assert(tl_lock_outbox_migrate_model(&q,"1.4.0",q.generation)==TL_LOCK_CONFLICT);
        assert(tl_lock_outbox_model(&q,"1.4.0")==TL_LOCK_CONFLICT);
        assert(!memcmp(&unchanged_journal,&journal_memory,sizeof(journal_memory)));
        assert(!tl_lock_runtime_init(&runtime,&features,&js,&qs,clock_source,emit,NULL));
        pending=0; published=0;
        tl_lock_runtime_poll(&runtime,++tick,0,0);
        tl_lock_runtime_poll(&runtime,++tick,0,0);
        assert(published==1 && !strcmp(last_message.json,old.messages[0].json));
        /* 新来源归新版本；旧来源原正文及防拆签名仍保留。 */
        now+=2000; f=heartbeat(format==4 ? 8 : 3,1,11);
        runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
        assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1);
        assert(runtime.outbox.count==2 && runtime.outbox.entries[1].reserved==1);
        assert(tl_lock_outbox_source_batch(&runtime.outbox,1,&batch)>0);
        assert(strstr(batch.messages[0].json,"\"modelVersion\":\"1.3.0\""));
        if(format==4 && output) {
            FILE *file=fopen(output,"wb"); assert(file);
            assert(fwrite(queue_memory.pages,1,2048,file)==2048); assert(!fclose(file));
        }
        assert(tl_lock_outbox_source_batch(&runtime.outbox,0,&batch)>0 && !memcmp(&old,&batch,sizeof(old)));
        assert(!tl_lock_outbox_open(&recovered,&qs));
        assert(tl_lock_outbox_source_batch(&recovered,1,&batch)>0);
        assert(strstr(batch.messages[0].json,"\"modelVersion\":\"1.3.0\""));
        /* v5选择器越界或扩展区污染，即使重算CRC也必须拒绝该页。 */
        for(i=0;i<2;++i) {
            memory good=queue_memory;
            unsigned char *page=queue_memory.pages[recovered.active_page];
            memset(queue_memory.pages[recovered.active_page^1],255,1024);
            if(i==0) { uint32_t invalid=2; memcpy(page+80+92,&invalid,4); } else page[994]=0;
            crc=model_crc(page); memcpy(page+1016,&crc,4);
            assert(tl_lock_outbox_open(&q,&qs)==TL_JOURNAL_CORRUPT);
            queue_memory=good;
        }
        /* 删除全部已证明来源后仍不隐式改槽或降回v3。 */
        assert(!tl_lock_outbox_open(&q,&qs));
        while(q.count) assert(!tl_lock_outbox_confirm(&q,q.entries[0].source_id));
        assert(q.mixed_models && tl_lock_outbox_model(&q,"1.4.0")==TL_LOCK_CONFLICT);
        assert(!tl_lock_outbox_open(&recovered,&qs) && recovered.mixed_models && !recovered.count);
    }
    /* 原不可信时间来源原样跨模型保留，不因迁移而获得上报资格。 */
    boot(1); f=heartbeat(3,1,10);
    { uint32_t untrusted=1703675705u; memcpy(f.payload+4,&untrusted,4); }
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1);
    original=runtime.outbox.entries[0];
    assert(!tl_lock_outbox_migrate_model(&runtime.outbox,"1.3.0",runtime.outbox.generation));
    assert(!tl_lock_outbox_open(&recovered,&qs));
    assert(!memcmp(&original,recovered.entries,sizeof(original)));
    assert(tl_lock_outbox_source_batch(&recovered,0,&batch)==TL_LOCK_INVALID && !batch.count);
    /* 满9条保持背压；新来源在重启后仍归当前模型。 */
    strcpy(features.model_version,"1.3.0");
    assert(!tl_lock_runtime_init(&runtime,&features,&js,&qs,clock_source,emit,NULL));
    for(i=1;i<TL_OUTBOX_LIMIT;++i) {
        now+=2000; f=heartbeat(3,1,10+i);
        assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1);
        assert(runtime.outbox.entries[i].reserved==1);
    }
    now+=2000; f=heartbeat(3,1,100);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==TL_LOCK_FULL);
    assert(!tl_lock_outbox_open(&recovered,&qs) && recovered.count==TL_OUTBOX_LIMIT);
    assert(!memcmp(&original,recovered.entries,sizeof(original)));
    assert(tl_lock_outbox_source_batch(&recovered,1,&batch)>0 && strstr(batch.messages[0].json,"\"modelVersion\":\"1.3.0\""));
    /* 三段uint16的完整旧版本范围，不截断模型文本。 */
    boot(1); assert(!tl_lock_outbox_model(&runtime.outbox,"65535.65535.65535"));
    f=heartbeat(3,1,10); assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1);
    assert(tl_lock_outbox_source_batch(&runtime.outbox,0,&old)>0);
    assert(!tl_lock_outbox_migrate_model(&runtime.outbox,"1.3.0",runtime.outbox.generation));
    assert(!tl_lock_outbox_open(&recovered,&qs));
    assert(tl_lock_outbox_source_batch(&recovered,0,&batch)>0 && !memcmp(&old,&batch,sizeof(old)));
    puts("v3/v4 to v5: 4100 byte cuts / original bytes and JSON / runtime models / third-version refusal / selector corruption: PASS");
    puts("v5 quarantine retained / nine slots and backpressure / max uint16 model version / reboot replay: PASS");
}
static void tamper_notices(void)
{
    tl_uart_frame f;
    tl_lock_batch a,b;
    tl_outbox_entry original;
    unsigned char wire[1024];
    unsigned cut;
    uint32_t utc;
    boot(1); f=heartbeat(8,1,10);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    assert(runtime.outbox.count==1 && !runtime.outbox.door_known && !runtime.outbox.count_known);
    original=runtime.outbox.entries[0];
    assert(*(uint32_t *)(queue_memory.pages[runtime.outbox.active_page]+36)==4);
    f=heartbeat(8,1,11);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==TL_LOCK_CONFLICT);
    f=heartbeat(8,1,10);
    assert(original.flags&16);
    assert(tl_lock_outbox_batch(&original,"1.3.0",&a)==2);
    assert(a.messages[1].kind==TL_MQTT_TAMPER_NOTICE);
    assert(strstr(a.messages[0].json,"\"tamperNotice\":1"));
    assert(strstr(a.messages[1].json,"\"rawPath\":8,\"rawState\":1"));
    assert(!strstr(a.messages[1].json,"doorOpen") && !strstr(a.messages[1].json,"cardUid"));
    assert(tl_lock_message_encode(&a.messages[1],wire,sizeof(wire),"project","device",1,0)>0);
    assert(!tl_lock_runtime_frame(&runtime,&f,++tick,1,1));
    f.payload[9]=0x28;
    assert(!tl_lock_runtime_frame(&runtime,&f,++tick,1,1) && runtime.outbox.count==1);
    boot(0);runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    f.payload[9]=0x18;assert(!tl_lock_runtime_frame(&runtime,&f,++tick,0,0));
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[0],"1.3.0",&b)==2);
    assert(!memcmp(&a,&b,sizeof(a)));
    assert(!tl_lock_outbox_confirm(&runtime.outbox,original.source_id));
    boot(0);runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    assert(!tl_lock_runtime_frame(&runtime,&f,++tick,0,0));
    now+=2000;f=heartbeat(8,1,10);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    assert(!runtime.outbox.door_known && !runtime.outbox.count_known);
    f=heartbeat(0,0,10);assert(!tl_lock_runtime_frame(&runtime,&f,++tick,0,0));
    assert(runtime.outbox.count==1); /* 空闲不产生恢复/清警来源。 */
    boot(1);runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    f=heartbeat(8,1,10);memset(f.payload+4,0,4);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[0],"1.3.0",&b)<0);
    assert(!tl_lock_runtime_frame(&runtime,&f,++tick,0,0));
    utc=1703675409u;memcpy(f.payload+4,&utc,4);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[1],"1.3.0",&b)<0);
    for(cut=0;cut<=1024;++cut) {
        boot(1);runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
        f=heartbeat(8,1,10);queue_memory.remaining=(int)cut;
        (void)tl_lock_runtime_frame(&runtime,&f,++tick,0,0);
        queue_memory.remaining=-1;boot(0);
        assert(runtime.outbox.count<=1);
        if(runtime.outbox.count) assert(tl_lock_outbox_batch(&runtime.outbox.entries[0],"1.3.0",&b)==2);
    }
    boot(1);runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    for(cut=0;cut<TL_OUTBOX_LIMIT;++cut) {now+=2000;f=heartbeat(8,1,10);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);}
    original=runtime.outbox.entries[0];now+=2000;f=heartbeat(8,1,10);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==TL_LOCK_FULL);
    assert(!memcmp(&original,&runtime.outbox.entries[0],sizeof(original)));
    puts("tamper notice / qualification / Sta2 / replay IDs / quarantine / no recovery / 1025 power cuts / queue pressure: PASS");
}
static void reliability_vectors(void)
{
    static memory archive_memory, overflow_memory;
    tl_journal_storage archive={read_page,erase_page,write_page,NULL,&archive_memory};
    tl_journal_storage overflow={read_page,erase_page,write_page,NULL,&overflow_memory};
    tl_lock_outbox check;
    tl_uart_frame f; tl_outbox_entry original; char id[37],version[33],other[37]; unsigned kind,i;
    const char *receipt="{\"messageId\":\"01a15d03-2b8f-7911-b343-255865c1492b\",\"modelVersion\":\"1.2.0\",\"kind\":\"EVENT\",\"status\":\"PERSISTED\"}";
    assert(!tl_uplink_receipt_parse(receipt,strlen(receipt),id,version,&kind) && kind==1);
    assert(tl_uplink_receipt_parse("{}",2,id,version,&kind)<0);
    assert(tl_uplink_receipt_parse(receipt,strlen(receipt)-1,id,version,&kind)<0);
    boot(1); runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    f=heartbeat(8,1,10);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    original=runtime.outbox.entries[0];tl_uuid_format(original.message_ids[0],id);tl_uuid_format(original.message_ids[1],other);
    assert(tl_lock_runtime_receipt(&runtime,id,"1.2.0",0)<0); /* 未转换未知回执不能删除。 */
    tl_lock_runtime_poll(&runtime,++tick,0,0);
    assert(tl_lock_runtime_receipt(&runtime,id,"9.0.0",0)<0);
    assert(tl_lock_runtime_receipt(&runtime,id,"1.2.0",1)<0);
    assert(!tl_lock_runtime_receipt(&runtime,id,"1.2.0",0));
    boot(0);runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    assert(runtime.outbox.count==1 && !memcmp(&original,&runtime.outbox.entries[0],sizeof(original)));
    tl_lock_runtime_poll(&runtime,++tick,0,0); /* 重启丢失部分回执，只会安全重发。 */
    tl_lock_runtime_poll(&runtime,++tick,0,0);pending=0;
    tl_lock_runtime_poll(&runtime,++tick,0,0);pending=0;
    tl_lock_runtime_poll(&runtime,++tick,0,0);
    for(i=0;i<12;++i) { pending=0; tl_lock_runtime_poll(&runtime,++tick,0,0); }
    assert(runtime.outbox.count==1); /* 所有数据与补查PUBACK仍不回收。 */
    assert(!tl_lock_runtime_receipt(&runtime,other,"1.2.0",1));
    tl_lock_runtime_poll(&runtime,++tick,0,0);assert(runtime.outbox.count==1);
    assert(!tl_lock_runtime_receipt(&runtime,id,"1.2.0",0));
    tl_lock_runtime_poll(&runtime,++tick,0,0);assert(runtime.outbox.count==0);
    boot(0);assert(runtime.outbox.count==0);
    puts("business receipts: exact IDs/model/kind, partial ACK + reboot, PUBACK never deletes, all facts release durably: PASS");

    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
    f=heartbeat(8,1,10);memset(f.payload+4,0,4);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);original=runtime.outbox.entries[0];
    assert(!tl_lock_outbox_maintenance(&runtime.outbox) && !runtime.outbox.count);
    assert(!tl_lock_outbox_open(&check,&archive) && check.count==1);
    assert(!memcmp(&original,&check.entries[0],sizeof(original)));
    for(i=0;i<TL_OUTBOX_LIMIT;++i) {
        now+=2000;f=heartbeat(8,1,10);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    }
    assert(runtime.outbox.count==TL_OUTBOX_LIMIT);
    now+=2000;f=heartbeat(8,1,10);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
    assert(!tl_lock_outbox_open(&check,&overflow) && check.count==1);original=check.entries[0];
    {
        static memory saved_main,saved_archive,saved_overflow;
        tl_lock_bank_status status[3], untouched[3];
        saved_main=queue_memory;saved_archive=archive_memory;saved_overflow=overflow_memory;
        assert(!tl_lock_outbox_bank_status(&runtime.outbox,status));
        assert(status[0].count==9 && status[1].count==1 && status[2].count==1);
        assert(status[0].generation==runtime.outbox.generation && status[2].generation==check.generation);
        assert(!memcmp(&saved_main,&queue_memory,sizeof(memory)) && !memcmp(&saved_archive,&archive_memory,sizeof(memory)) &&
            !memcmp(&saved_overflow,&overflow_memory,sizeof(memory)));
        memset(untouched,0xa5,sizeof(untouched));memcpy(status,untouched,sizeof(status));archive_memory.fail_read=1;
        assert(tl_lock_outbox_bank_status(&runtime.outbox,status)==TL_JOURNAL_IO && !memcmp(status,untouched,sizeof(status)));
        archive_memory.fail_read=0;
        puts("storage status: validated persistent pages, IO failure closed, no writes: PASS");
    }
    boot(0);assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    assert(!tl_lock_outbox_confirm(&runtime.outbox,runtime.outbox.entries[0].source_id));
    assert(!tl_lock_outbox_maintenance(&runtime.outbox));
    assert(runtime.outbox.count==TL_OUTBOX_LIMIT);
    assert(!memcmp(&original,&runtime.outbox.entries[TL_OUTBOX_LIMIT-1],sizeof(original)));
    assert(!tl_lock_outbox_open(&check,&overflow) && !check.count);
    assert(!tl_lock_outbox_open(&check,&archive) && check.count==1);
    puts("quarantine separate bank preserves original; full queue alarm survives reboot and replays original IDs after release: PASS");
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    for(i=1;i<=10;++i) { f=heartbeat(3,1,i);assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1); }
    assert(!tl_lock_outbox_confirm(&runtime.outbox,runtime.outbox.entries[0].source_id));
    assert(!tl_lock_outbox_maintenance(&runtime.outbox));assert(runtime.outbox.unlock_count==10);
    assert(!tl_lock_runtime_frame(&runtime,&f,++tick,1,0)); /* 搬移后重复原计数不能创建新来源。 */
    for(i=11;i<=19;++i) { f=heartbeat(3,1,i);assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1); }
    assert(!tl_lock_outbox_open(&check,&overflow) && check.count==9);
    f=heartbeat(3,1,20);assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==TL_LOCK_FULL);
    assert(runtime.outbox.count==9 && !tl_lock_outbox_open(&check,&overflow) && check.count==9);
    puts("overflow transfer keeps unlock dedup watermark; combined full returns explicit backpressure without eviction: PASS");

    {
        static memory saved_queue,saved_archive;
        unsigned cut,mode,j; tl_outbox_entry item;
        boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
        archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
        assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
        runtime.features.protocol.verified_operations|=TL_CTL_TAMPER_NOTICE;
        f=heartbeat(8,1,10);memset(f.payload+4,0,4);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
        assert(!tl_lock_outbox_maintenance(&runtime.outbox));
        f=heartbeat(8,1,11);memset(f.payload+4,0,4);assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
        item=runtime.outbox.entries[0];saved_queue=queue_memory;saved_archive=archive_memory;
        for(mode=0;mode<2;++mode) for(cut=0;cut<=1024;++cut) {
            queue_memory=saved_queue;archive_memory=saved_archive;boot(0);
            assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
            if(mode) queue_memory.remaining=(int)cut;else archive_memory.remaining=(int)cut;
            tl_lock_outbox_maintenance(&runtime.outbox);
            queue_memory.remaining=archive_memory.remaining=-1;boot(0);
            assert(!tl_lock_outbox_open(&check,&archive));
            j=0;
            if(runtime.outbox.count && !memcmp(&item,&runtime.outbox.entries[0],sizeof(item))) ++j;
            for(i=0;i<check.count;++i) if(!memcmp(&item,&check.entries[i],sizeof(item))) ++j;
            assert(j); /* 目标提交或来源回收任一字节掉电，至少一个原件始终存在。 */
            assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
            assert(!tl_lock_outbox_maintenance(&runtime.outbox));
            assert(!runtime.outbox.count && !tl_lock_outbox_open(&check,&archive) && check.count==2);
        }
        puts("archive two-phase move: 2050 byte cuts, original never absent, duplicate handoff resumes idempotently: PASS");
    }

}

static void timeout_isolation_vectors(void)
{
    tl_command_cache cache;
    tl_uart_frame frame;
    char old[37], next[37];
    unsigned i, before;
    now=1792065340349ULL; boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,40); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,old);
    assert(command(&cache,old,"closeLock","{}")==1 && sends==1);
    tick+=6001; now+=6001; tl_lock_runtime_poll(&runtime,tick,1,0);
    assert(!runtime.control.active && runtime.journal.entries[0].state==TL_CTL_UNKNOWN);
    assert(unknown_reports==1 && !strcmp(unknown_id,old));
    tl_lock_runtime_poll(&runtime,++tick,1,0); assert(unknown_reports==1);
    assert(runtime.control.reply_taint&TL_CTL_TAINT_ACK);
    frame=heartbeat(0,0,40); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,next); assert(command(&cache,next,"openLock","{}")==2 && sends==2);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    assert(!runtime.control.entries[1].controller_ack && !completed);
    frame=heartbeat(1,1,41);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1 && completed==1);
    assert(!strcmp(completed_id,next) && runtime.journal.entries[0].state==TL_CTL_UNKNOWN);
    boot(0); tl_command_init(&cache);
    assert(runtime.control.reply_taint&TL_CTL_TAINT_ACK);
    for(i=0;i<9;++i) {
        now+=100; tick+=100; tl_client_next_id(NULL,next); before=sends;
        assert(command(&cache,next,"closeLock","{}")>0 && sends==before+1);
        frame.command=0xA2; frame.size=1; frame.payload[0]=0;
        assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
        assert(!runtime.control.entries[runtime.control.active-1].controller_ack);
        tick+=6001; now+=6001; tl_lock_runtime_poll(&runtime,tick,1,0);
        assert(!runtime.control.active);
    }
    before=sends; assert(command(&cache,old,"closeLock","{}")>0 && sends==before);
    assert(runtime.journal.entries[0].state==TL_CTL_UNKNOWN);
    puts("timeout close then open / real Path1 completion / reboot ACK taint / 9 unknown RAM slots recycled / durable replay no resend: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL,next);
    assert(command(&cache,next,"cancelLockAlarm","{}")==1);
    frame.command=10; frame.size=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    assert(runtime.journal.entries[0].state==TL_CTL_UNKNOWN &&
        runtime.journal.entries[0].result==TL_CTL_RECEIPT_ONLY && !completed);
    boot(0);
    assert(!(runtime.control.reply_taint&TL_CTL_TAINT_ACK));
    puts("receipt-only UNKNOWN remains not success / reboot distinguishes received transport from missing reply: PASS");
    boot(1); tl_command_init(&cache);
    for(i=0;i<9;++i) {
        now+=100; tick+=100; tl_client_next_id(NULL,next);
        if(!i) strcpy(old,next);
        before=sends;
        assert(command(&cache,next,"readRelockDelay","{}")>0 && sends==before+1);
        now+=6001; tick+=6001; tl_lock_runtime_poll(&runtime,tick,1,0);
        assert(!runtime.control.active);
    }
    tl_command_init(&cache); before=sends;
    assert(command(&cache,old,"readRelockDelay","{}")>0 && sends==before);
    assert(strstr(cache.replies[0].json,"COMMAND_EXPIRED"));
    puts("9 timed-out read queries recycle expired RAM identities / evicted old ID cannot reissue UART: PASS");
}

static void quarantine_vectors(void)
{
    static memory archive_memory, overflow_memory, saved;
    tl_journal_storage archive={read_page,erase_page,write_page,NULL,&archive_memory};
    tl_journal_storage overflow={read_page,erase_page,write_page,NULL,&overflow_memory};
    tl_quarantine_pending q; tl_lock_message message; tl_lock_outbox check;
    tl_uart_frame frame; unsigned cursor=0, cut; char receipt[512]; size_t n;
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    frame=heartbeat(8,1,10);memset(frame.payload+4,0,4);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,0,0)==1);
    assert(!tl_lock_outbox_maintenance(&runtime.outbox));
    assert(tl_quarantine_prepare(&runtime.outbox,&cursor,&q,&message)==1 && q.bank==1);
    assert(!memcmp(q.entry.raw,"\0\0\0\0",4));
    assert(message.kind==TL_MQTT_QUARANTINE_REPORT && message.size<=512);
    assert(tl_quarantine_query(&q,&message)==1);
    n=message.size;memcpy(receipt,message.json,n-1);strcpy(receipt+n-1,",\"status\":\"PERSISTED\"}");
    assert(!tl_quarantine_match(&q,receipt,strlen(receipt)));
    assert(tl_quarantine_match(&q,"{}",2)<0);
    q.digest[0]^=1;assert(tl_quarantine_match(&q,receipt,strlen(receipt))<0);q.digest[0]^=1;
    assert(tl_lock_outbox_quarantine_confirm(&runtime.outbox,q.bank,&q.entry,"9.0.0",q.identity)<0);
    saved=archive_memory;
    for(cut=0;cut<=1025;cut++) {
        archive_memory=saved;archive_memory.remaining=(int)cut;
        (void)tl_lock_outbox_quarantine_confirm(&runtime.outbox,q.bank,&q.entry,q.model,q.identity);
        archive_memory.remaining=-1;
        assert(!tl_lock_outbox_open(&check,&archive));assert(check.count<=1);
        if(check.count)assert(!memcmp(&check.entries[0],&q.entry,sizeof(q.entry)));
    }
    archive_memory=saved;runtime.outbox_cursor=runtime.outbox.count;
    tick+=6000;tl_lock_runtime_poll(&runtime,tick,0,0);
    assert(runtime.quarantine_state==1 && pending && last_message.kind==TL_MQTT_QUARANTINE_REPORT);
    pending=0;tl_lock_runtime_poll(&runtime,++tick,0,0);
    assert(last_message.kind==TL_MQTT_QUARANTINE_QUERY && pending);
    pending=0;tl_lock_runtime_poll(&runtime,++tick,0,0);
    assert(!tl_lock_outbox_open(&check,&archive) && check.count==1);
    tick+=6000;tl_lock_runtime_poll(&runtime,tick,0,0);
    assert(runtime.quarantine_state==1 && last_message.kind==TL_MQTT_QUARANTINE_REPORT);
    assert(!tl_lock_runtime_quarantine_receipt(&runtime,receipt,strlen(receipt)));
    pending=0;archive_memory.remaining=0;tl_lock_runtime_poll(&runtime,++tick,0,0);
    assert(!tl_lock_outbox_open(&check,&archive) && check.count==1);
    archive_memory.remaining=-1;tick+=1001;tl_lock_runtime_poll(&runtime,tick,0,0);
    assert(!tl_lock_outbox_open(&check,&archive) && check.count==0);
    puts("quarantine original UTC / exact receipt / PUBACK retains / lost receipt retries / 1026 recovery cuts / failed erase retry: PASS");
}

static size_t quarantine_receipt(const tl_lock_message *m,char out[512])
{
    size_t n;
    assert(m && m->size>2 && m->size<511);
    n=m->size;
    memcpy(out,m->json,n-1);
    strcpy(out+n-1,",\"status\":\"PERSISTED\"}");
    return strlen(out);
}
static void quarantine_tamper(uint32_t utc,uint32_t count)
{
    tl_uart_frame f=heartbeat(8,1,count);
    memcpy(f.payload+4,&utc,4);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,0,0)==1);
}
static void quarantine_record(uint32_t utc,uint32_t count)
{
    tl_uart_frame f=heartbeat(3,1,count);
    memcpy(f.payload+4,&utc,4);
    assert(tl_lock_runtime_frame(&runtime,&f,++tick,1,0)==1);
}
static void quarantine_bank_vectors(void)
{
    static memory archive_memory,overflow_memory;
    tl_journal_storage archive={read_page,erase_page,write_page,NULL,&archive_memory};
    tl_journal_storage overflow={read_page,erase_page,write_page,NULL,&overflow_memory};
    unsigned char source[16];
    tl_quarantine_pending q;tl_lock_message message;
    unsigned cursor,i,before;size_t n;char receipt[512];
    /* 真实形状：隔离9/9 + 主库2；主库无效来源不依赖搬移即可按原件上报回收。 */
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    for(i=0;i<TL_OUTBOX_LIMIT;++i)quarantine_tamper(0,10+i);
    for(i=0;i<TL_OUTBOX_LIMIT;++i)assert(!tl_lock_outbox_maintenance(&runtime.outbox));
    {tl_lock_outbox fresh;assert(!tl_lock_outbox_open(&fresh,&archive)&&fresh.count==TL_OUTBOX_LIMIT);}
    quarantine_record(0,100);quarantine_record(0,101);
    assert(runtime.outbox.count==2);
    cursor=TL_OUTBOX_LIMIT;
    assert(tl_quarantine_prepare(&runtime.outbox,&cursor,&q,&message)==1&&q.bank==0);
    assert(!memcmp(q.entry.raw,"\0\0\0\0",4));
    memcpy(source,q.entry.source_id,16);
    assert(!tl_lock_outbox_quarantine_confirm(&runtime.outbox,q.bank,&q.entry,q.model,q.identity));
    assert(runtime.outbox.count==1&&memcmp(runtime.outbox.entries[0].source_id,source,16));
    {tl_lock_outbox fresh;assert(!tl_lock_outbox_open(&fresh,&archive)&&fresh.count==TL_OUTBOX_LIMIT);}
    puts("quarantine main invalid source reports from full-archive shape / exact delete keeps archive: PASS");

    /* 溢出：主满时无效报警进入溢出，仍按原件身份上报和回收。 */
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    for(i=0;i<TL_OUTBOX_LIMIT;++i)quarantine_record((uint32_t)(now/1000)+i,200+i);
    assert(runtime.outbox.count==TL_OUTBOX_LIMIT);
    quarantine_tamper(0,300);
    {tl_lock_outbox fresh;assert(!tl_lock_outbox_open(&fresh,&overflow)&&fresh.count==1);}
    cursor=2*TL_OUTBOX_LIMIT;
    assert(tl_quarantine_prepare(&runtime.outbox,&cursor,&q,&message)==1&&q.bank==2);
    assert(!tl_lock_outbox_quarantine_confirm(&runtime.outbox,q.bank,&q.entry,q.model,q.identity));
    {tl_lock_outbox fresh;assert(!tl_lock_outbox_open(&fresh,&overflow)&&fresh.count==0);}
    assert(runtime.outbox.count==TL_OUTBOX_LIMIT);
    puts("quarantine overflow invalid alarm reports by original identity / delete only overflow: PASS");

    /* 旧1.0.0模型：混合页选择原模型，错误模型不删。 */
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_model(&runtime.outbox,"1.0.0"));
    quarantine_record(0,400);
    assert(!tl_lock_outbox_migrate_model(&runtime.outbox,"1.2.0",runtime.outbox.generation));
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    assert(!tl_lock_outbox_maintenance(&runtime.outbox));
    cursor=0;
    assert(tl_quarantine_prepare(&runtime.outbox,&cursor,&q,&message)==1&&q.bank==1&&!strcmp(q.model,"1.0.0"));
    assert(tl_lock_outbox_quarantine_confirm(&runtime.outbox,q.bank,&q.entry,"1.2.0",q.identity)==TL_LOCK_CONFLICT);
    assert(!tl_lock_outbox_quarantine_confirm(&runtime.outbox,q.bank,&q.entry,"1.0.0",q.identity));
    {tl_lock_outbox fresh;assert(!tl_lock_outbox_open(&fresh,&archive)&&fresh.count==0);}
    puts("quarantine legacy 1.0.0 model selection / wrong model keeps original / exact model deletes: PASS");

    /* PC已确认竞态：回执到达时主原件已不存在，必须退出pending而非无限重试。 */
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    quarantine_record(0,500);
    assert(runtime.outbox.count==1);memcpy(source,runtime.outbox.entries[0].source_id,16);
    runtime.outbox_cursor=runtime.outbox.count;
    tick+=6000;now+=6000;pending=0;
    tl_lock_runtime_poll(&runtime,tick,0,0);
    assert(runtime.quarantine_state==1&&pending&&last_message.kind==TL_MQTT_QUARANTINE_REPORT);
    pending=0;tl_lock_runtime_poll(&runtime,++tick,0,0);
    assert(runtime.quarantine_state==2&&pending&&last_message.kind==TL_MQTT_QUARANTINE_QUERY);
    n=quarantine_receipt(&last_message,receipt);
    assert(!tl_lock_runtime_confirm(&runtime,source));
    assert(runtime.outbox.count==0);
    assert(!tl_lock_runtime_quarantine_receipt(&runtime,receipt,n));
    pending=0;tl_lock_runtime_poll(&runtime,++tick,0,0);
    assert(runtime.quarantine_state==0);
    before=published;
    quarantine_record((uint32_t)(now/1000),600);
    runtime.outbox_cursor=0;runtime.replay_at=0;drain();
    assert(published>before);
    puts("quarantine receipt after PC-confirm exits pending / later normal batch not blocked: PASS");
}

int main(int argc,char **argv)
{
    tl_command_cache cache;
    tl_uart_frame frame;
    tl_lock_request request;
    char id[37], other[37], request_id[37], original[256], input[192];
    unsigned char encrypted[50], raw[16], source[16];
    tl_lock_batch before, after;
    unsigned i, fields;
    int n;
    assert(sizeof(tl_runtime_features)==104 && offsetof(tl_runtime_features,clock_uncertainty_ms)==100);
    boot(1); tl_command_init(&cache); frame = heartbeat(0, 0, 10);
    assert(!tl_lock_runtime_frame(&runtime, &frame, tick, 1, 0));
    tl_client_next_id(NULL, id); n = command(&cache, id, "openLock", "{}"); assert(n == 1 && sends == 1 && last_size == 9);
    assert(strstr(cache.replies[0].json, "\"ACK\"")); strcpy(original, cache.replies[0].json);
    assert(command(&cache, id, "openLock", "{}")==1 && sends==1 && !strcmp(original, cache.replies[0].json));
    frame = heartbeat(3, 1, 11); assert(tl_lock_runtime_frame(&runtime, &frame, ++tick, 1, 0)==1 && !completed);
    frame = heartbeat(1, 1, 12); assert(tl_lock_runtime_frame(&runtime, &frame, ++tick, 1, 0)==1 && completed==1);
    assert(runtime.outbox.count==3 && runtime.journal.entries[0].state==TL_CTL_REPORTED);
    assert(tl_lock_runtime_frame(&runtime, &frame, ++tick, 1, 0)==0 && runtime.outbox.count==3);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[1], "1.2.0", &before)==2);
    assert(strstr(before.messages[1].json, "LOCAL_PASSWORD"));
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[2], "1.2.0", &after)==2);
    assert(strstr(after.messages[1].json, "REMOTE"));
    puts("platform action / physical PIN / distinct records / repeated heartbeat: PASS");
    boot(0); tl_command_init(&cache);
    n=command(&cache, id, "openLock", "{}");
    if (!(n==1 && sends==1 && strstr(cache.replies[0].json, "SUCCESS"))) fprintf(stderr,"replay result=%d sends=%u body=%s\n",n,sends,cache.replies[0].json);
    assert(n==1 && sends==1 && strstr(cache.replies[0].json, "SUCCESS"));
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[1], "1.2.0", &after)==2 && !memcmp(&before, &after, sizeof(before)));
    frame = heartbeat(1, 1, 12); assert(tl_lock_runtime_frame(&runtime, &frame, ++tick, 1, 0)==0);
    drain(); assert(published==6 && runtime.outbox.count==4);
    /* 新启动产生当前属性基线；确认该基线后继续原有来源回收向量。 */
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[3], "1.2.0", &after)==1);
    memcpy(source, runtime.outbox.entries[3].source_id, 16);
    assert(!tl_lock_runtime_confirm(&runtime, source) && runtime.outbox.count==3);
    memcpy(source, runtime.outbox.entries[1].source_id, 16);
    assert(!tl_lock_runtime_confirm(&runtime, source) && runtime.outbox.count==2);
    boot(0); assert(runtime.outbox.count==2 && runtime.outbox.unlock_count==12);
    puts("reboot replay / original message IDs / PUBACK retained / confirmed removal: PASS");
    {
        tl_runtime_confirmation box;
        assert(sizeof(box)==36); memset(&box,0,sizeof(box));
        memcpy((void *)box.source_id,runtime.outbox.entries[0].source_id,16);
        box.seq=1; box.generation=runtime.outbox.generation-1; box.ready=TL_RUNTIME_CONFIRM_READY;
        tl_lock_runtime_maintain(&runtime,&box);
        assert(!box.ready && box.completed_seq==1 && box.result==TL_CTL_CONFLICT && runtime.outbox.count==2);
        box.seq=2; box.generation=runtime.outbox.generation; box.ready=TL_RUNTIME_CONFIRM_READY;
        pending=1; runtime.published=1;
        tl_lock_runtime_maintain(&runtime,&box);
        assert(box.completed_seq==2 && box.result==TL_CTL_BUSY && runtime.outbox.count==2);
        runtime.published=pending=0; box.seq=3; box.ready=TL_RUNTIME_CONFIRM_READY;
        tl_lock_runtime_maintain(&runtime,&box);
        assert(!box.result && box.completed_seq==3 && runtime.outbox.count==1);
        box.ready=TL_RUNTIME_CONFIRM_READY; tl_lock_runtime_maintain(&runtime,&box);
        assert(runtime.outbox.count==1 && box.completed_seq==3);
        boot(0); assert(runtime.outbox.count==1);
    }
    puts("PC confirmation mailbox / stale generation and busy refused / durable exact-source release / sequence replay refused: PASS");
    {
        unsigned char different[32];
        memcpy(different,runtime.outbox.identity_digest,32); different[0]^=1;
        assert(tl_lock_outbox_identity(&runtime.outbox,different)==TL_LOCK_CONFLICT);
        boot(0); assert(runtime.outbox.count==1);
    }
    puts("durable source identity / cross-device project or credential rebinding refused: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL, id);
    assert(command(&cache, id, "setRelockDelay", "{\"seconds\":5}")==1 && sends==1);
    assert(command(&cache, id, "setRelockDelay", "{\"seconds\":6}")==-1 && sends==1);
    tl_client_next_id(NULL, other);
    assert(command(&cache, other, "setRelockDelay", "{\"seconds\":5,\"extra\":1}")==2 && sends==1 && strstr(cache.replies[1].json,"INVALID_INPUT"));
    puts("nonempty input conflicts / closed schema: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL, id); erase_delay = 16000;
    assert(command(&cache, id, "closeLock", "{}")==1 && sends==0 && strstr(cache.replies[0].json, "COMMAND_EXPIRED"));
    erase_delay = 0;
    boot(0); tl_command_init(&cache);
    assert(command(&cache,id,"closeLock","{}")==1 && !sends && strstr(cache.replies[0].json,"COMMAND_EXPIRED"));
    puts("slow durable write / last moment expiry / zero UART: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL, id); fail_send = 1;
    assert(command(&cache, id, "closeLock", "{}")==1 && sends==1 && runtime.journal.entries[0].state==TL_CTL_UNKNOWN);
    boot(0); tl_command_init(&cache); assert(command(&cache, id, "closeLock", "{}")==1 && sends==1);
    puts("partial UART / durable unknown / reboot no reissue: PASS");
    boot(1); tl_command_init(&cache); frame=heartbeat(0,0,20);
    assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0)); tl_client_next_id(NULL,id); fail_send=1;
    assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    fail_send=0; boot(0); frame=heartbeat(0,0,20);
    assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0)); tl_command_init(&cache); tl_client_next_id(NULL,other);
    assert(command(&cache,other,"openLock","{}")==1 && sends==1 && strstr(cache.replies[0].json,"PREVIOUS_OPEN_UNRESOLVED"));
    frame=heartbeat(1,1,21); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1 && !completed);
    puts("unresolved old open survives reboot / late remote record never completes new command: PASS");
    boot(1); tl_command_init(&cache); frame=heartbeat(0,0,10);
    assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0)); tl_client_next_id(NULL,id);
    assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    queue_memory.remaining=0; frame=heartbeat(1,1,11);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==TL_JOURNAL_IO && !completed);
    assert(runtime.journal.entries[0].state==TL_CTL_PENDING && runtime.control.active);
    queue_memory.remaining=-1; boot(0); assert(runtime.unresolved_open && runtime.outbox.count==1);
    puts("record durable commit precedes command SUCCESS / interrupted record retains unresolved command: PASS");
    boot(1); tl_client_next_id(NULL, id); seal(id, "registerPasswordUser", 1, encrypted);
    assert(!tl_lock_seal_open(tl_client_journal_digest, NULL, id, "registerPasswordUser", encrypted, &request));
    assert(!memcmp(request.secret, "123456", 6) && request.user_id==9);
    tl_client_next_id(NULL, other);
    assert(tl_lock_seal_open(tl_client_journal_digest, NULL, other, "registerPasswordUser", encrypted, &request)<0 && !request.secret[0]);
    encrypted[49]^=1; assert(tl_lock_seal_open(tl_client_journal_digest, NULL, id, "registerPasswordUser", encrypted, &request)<0);
    encrypted[49]^=1;
    strcpy(request_id,id); tl_client_next_id(NULL,id);
    n=snprintf(input,sizeof(input),"{\"requestId\":\"%s\",\"sealed\":\"",request_id);
    for (i=0; i<50; ++i) snprintf(input+n+i*2, sizeof(input)-(size_t)n-i*2, "%02x", encrypted[i]);
    strcpy(input+n+100, "\"}"); tl_command_init(&cache);
    assert(command(&cache, id, "registerPasswordUser", input)==1 && sends==1 && last_wire[3]==17);
    assert(!strstr(cache.replies[0].json, "123456") && !strstr(cache.replies[0].json, "sealed"));
    tl_client_next_id(NULL,other);
    assert(command(&cache,other,"registerPasswordUser",input)==2 && sends==1 && strstr(cache.replies[1].json,"SEALED_REQUEST_REPLAY"));
    puts("AES-GCM sealed user / command identity binding / modified tag / no secret reply: PASS");
    boot(1); frame=heartbeat(3,1,1); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1);
    {
        memory saved = queue_memory;
        tl_lock_outbox q, recovered;
        tl_journal_storage storage = {read_page,erase_page,write_page,NULL,&queue_memory};
        tl_uart_heartbeat hb;
        frame=heartbeat(1,1,2); assert(tl_lock_uart_heartbeat(&frame,&hb)==1);
        assert(tl_lock_uart_record(&hb,1,0,raw,&fields)==1);
        for (i=0;i<=1024;++i) {
            queue_memory=saved; assert(!tl_lock_outbox_open(&q,&storage)); queue_memory.remaining=(int)i;
            n=tl_lock_outbox_push(&q,raw,fields,0,tl_client_next_id,NULL);
            assert(i==1024 ? n==1 : n==TL_JOURNAL_IO);
            queue_memory.remaining=-1; assert(!tl_lock_outbox_open(&recovered,&storage));
            assert(recovered.count==(i==1024 ? 2u : 1u));
            assert(!memcmp(&recovered.entries[0],&runtime.outbox.entries[0],sizeof(tl_outbox_entry)));
        }
        queue_memory=saved; assert(!tl_lock_outbox_open(&q,&storage));
        assert(tl_lock_outbox_model(&q,"1.3.0")==TL_LOCK_CONFLICT);
    }
    puts("outbox 1025 byte power cuts / prior record preserved / model binding immutable: PASS");
    boot(1);
    for (i=1;i<=TL_OUTBOX_LIMIT;++i) {
        frame=heartbeat(3,1,i); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1);
    }
    frame=heartbeat(3,1,TL_OUTBOX_LIMIT+1); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==TL_LOCK_FULL);
    assert(runtime.queue_full==1);
    tl_command_init(&cache); tl_client_next_id(NULL,id);
    assert(command(&cache,id,"openLock","{}")==1 && !sends && strstr(cache.replies[0].json,"RECORD_CAPACITY"));
    puts("bounded queue / no silent eviction / remote action blocked when recording unavailable: PASS");
    frame=heartbeat(0,0,TL_OUTBOX_LIMIT); frame.payload[8]=1;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && runtime.status_dirty);
    drain(); memcpy(source,runtime.outbox.entries[0].source_id,16); assert(!tl_lock_runtime_confirm(&runtime,source));
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !runtime.status_dirty && runtime.outbox.count==TL_OUTBOX_LIMIT);
    puts("status full-queue retry after confirmed capacity release: PASS");
    boot(1); frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    now+=2000; frame=heartbeat(0,0,0); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    assert(runtime.outbox.count_known && runtime.outbox.unlock_count==0 && runtime.outbox.count_epoch_utc==(uint32_t)(now/1000));
    boot(0); frame=heartbeat(3,1,11); frame.payload[4]-=3;
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==TL_LOCK_CONFLICT);
    now+=2000; frame=heartbeat(3,1,1); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1 && runtime.outbox.unlock_count==1);
    puts("observed idle zero count reset / durable epoch / stale old record refused / new PIN retained: PASS");
    {
        static const char *const names[]={"openLock","closeLock","readRelockDelay","setRelockDelay","cancelLockAlarm",
            "setBuzzer","playVoice","registerPasswordUser","registerCardUser","removePasswordUser","removeCardUser",
            "setLockTime","restoreFactory"};
        static const char *const args[]={"{}","{}","{}","{\"seconds\":5}","{}","{\"operation\":0}",
            "{\"voiceId\":11}","{}","{}","{\"userId\":9}","{\"userId\":9}","{}","{}"};
        unsigned expected_sends=0, expected_completed=0;
        boot(1); tl_command_init(&cache); frame=heartbeat(0,0,10);
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        for (i=0;i<TL_CTL_OPERATION_COUNT;++i) {
            now+=100; tick+=100; tl_client_next_id(NULL,id);
            if (i==TL_CTL_PASSWORD || i==TL_CTL_CARD) {
                unsigned j;
                tl_client_next_id(NULL,request_id); seal(request_id,names[i],i==TL_CTL_PASSWORD ? 1 : 2,encrypted);
                n=snprintf(input,sizeof(input),"{\"requestId\":\"%s\",\"sealed\":\"",request_id);
                for (j=0;j<50;++j) snprintf(input+n+j*2,sizeof(input)-(size_t)n-j*2,"%02x",encrypted[j]);
                strcpy(input+n+100,"\"}");
            } else strcpy(input,args[i]);
            ++expected_sends;
            assert(command(&cache,id,names[i],input)==(int)i+1 && sends==expected_sends && strstr(cache.replies[i].json,"ACK"));
            assert(command(&cache,id,names[i],input)==(int)i+1 && sends==expected_sends);
            if (i==TL_CTL_OPEN) {
                frame=heartbeat(1,1,11);
                assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1 && completed==1);
                ++expected_completed;
            } else if (i==TL_CTL_READ_DELAY) {
                frame.command=9; frame.size=1; frame.payload[0]=5;
                assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && completed==expected_completed+1);
                ++expected_completed;
            } else {
                frame.command=i==TL_CTL_CANCEL_ALARM ? 10 : 0xA2;
                frame.size=i==TL_CTL_CANCEL_ALARM ? 0 : 1; frame.payload[0]=0;
                assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
                if(i==TL_CTL_CLOSE) {
                    ++expected_completed;
                    assert(runtime.journal.entries[i].state==TL_CTL_REPORTED);
                    assert(!strcmp(completed_id,id) && !strcmp(completed_output,"{}"));
                } else if(i==TL_CTL_SET_DELAY) {
                    ++expected_sends;
                    frame.command=9; frame.size=1; frame.payload[0]=5;
                    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)); ++expected_completed;
                } else if(i==TL_CTL_TIME) {
                    frame=heartbeat(0,0,11);
                    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)); ++expected_completed;
                }
            }
            assert(!runtime.control.active);
            assert(completed==expected_completed);
            assert(command(&cache,id,names[i],input)==(int)i+1 && sends==expected_sends);
        }
        tl_client_next_id(NULL,id); assert(command(&cache,id,"readDoorState","{}")==14 && sends==14);
        tl_client_next_id(NULL,id); assert(command(&cache,id,"readFirmwareVersion","{}")==15 && sends==14);
        assert(runtime.journal.count==14 && cache.count==15 && runtime.control.count==TL_CTL_CACHE_SIZE);
        strcpy(original,cache.replies[0].command_id);
        for (i=0;i<30;++i) {
            now+=30000; tick+=30000;
            if (cache.count==TL_COMMAND_CACHE_LIMIT) tl_command_collect(&cache,now);
            tl_client_next_id(NULL,id);
            assert(command(&cache,id,"closeLock","{}")>0 && sends==15+i);
            frame.command=0xA2; frame.size=1; frame.payload[0]=0;
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !runtime.control.active);
        }
        assert(command(&cache,original,"openLock","{}")<0 && sends==44);
        assert(runtime.journal.rejected_through_ms && cache.rejected_through_ms);
    }
    puts("all 15 commands in one boot / close RT_OK controller success / delay readback / persistent identities survive RAM retirement: PASS");
    puts("30 later commands / expired journal and RAM collection / old command never reissued: PASS");
    boot(1);
    frame=heartbeat(3,1,1); memset(frame.payload+4,0,4);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,0,0)==1 && runtime.outbox.count==1);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[0],"1.2.0",&before)<0 && !before.count);
    boot(0); assert(runtime.outbox.count==1 && (runtime.outbox.entries[0].flags&8));
    frame=heartbeat(3,1,2); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1);
    drain(); assert(published==2 && runtime.outbox.count==2);
    tl_lock_runtime_poll(&runtime,++tick,1,1);
    assert(runtime.outbox.count==3 && tl_lock_outbox_batch(&runtime.outbox.entries[2],"1.2.0",&before)==2);
    assert(before.messages[1].kind==TL_MQTT_DOOR_CHANGED);
    puts("unknown UTC/door retained across reboot / no fabricated facts / later records progress / sensor event: PASS");
    {
        tl_outbox_entry saved=runtime.outbox.entries[runtime.outbox.count-1];
        static const uint32_t invalid[]={1u,1704067199u,4102444800u,0xffffffffu};
        unsigned j,k;
        for(j=0;j<sizeof(invalid)/sizeof(invalid[0]);++j) {
            tl_outbox_entry entry=saved;
            for(k=0;k<4;++k) entry.raw[k]=(unsigned char)(invalid[j]>>(k*8));
            assert(tl_lock_outbox_batch(&entry,"1.2.0",&before)==TL_LOCK_INVALID && !before.count);
            assert(!memcmp(&saved,&runtime.outbox.entries[runtime.outbox.count-1],sizeof(saved)));
        }
    }
    puts("nonzero default/implausible UTC isolated / original persisted source unchanged: PASS");
    /* PC 清单夹具保留隔离来源及两条完整业务来源，不被后续独立用例覆盖。 */
    if(argc>=2) {
        FILE *fixture=fopen(argv[1],"wb"); assert(fixture);
        assert(fwrite(queue_memory.pages,1,2048,fixture)==2048); assert(!fclose(fixture));
    }
    boot(1);
    tl_lock_runtime_poll(&runtime, ++tick, 1, 1);
    assert(runtime.outbox.count == 1);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[0], "1.2.0", &before) == 1);
    {
        tl_outbox_entry retained = runtime.outbox.entries[0];
        boot(0);
        /* 跨启动/极性更正后的首个新观测只建属性基线，不补造离线门态变化。 */
        tl_lock_runtime_poll(&runtime, ++tick, 1, 0);
        assert(runtime.outbox.count == 2);
        assert(!memcmp(&retained, &runtime.outbox.entries[0], sizeof(retained)));
        assert(tl_lock_outbox_batch(&runtime.outbox.entries[1], "1.2.0", &after) == 1);
        assert(after.messages[0].kind == TL_MQTT_PROPERTY);
        tl_lock_runtime_poll(&runtime, ++tick, 1, 1);
        assert(runtime.outbox.count == 3);
        assert(tl_lock_outbox_batch(&runtime.outbox.entries[2], "1.2.0", &after) == 2);
        assert(after.messages[1].kind == TL_MQTT_DOOR_CHANGED);
    }
    puts("new boot door baseline / polarity correction without fabricated transition / preserved historical source / next observed event: PASS");
    {
        static const uint32_t invalid[]={0u,1u,1704067199u,4102444800u,0xffffffffu};
        unsigned j,k;
        for(j=0;j<sizeof(invalid)/sizeof(invalid[0]);++j) {
            tl_outbox_entry retained;
            unsigned queued;
            boot(1); frame=heartbeat(0,0,2);
            for(k=0;k<4;++k) frame.payload[4+k]=(unsigned char)(invalid[j]>>(8*k));
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
            queued=runtime.outbox.count;
            if(queued) {
                retained=runtime.outbox.entries[0];
                assert(tl_lock_outbox_batch(&retained,"1.2.0",&before)<0);
            }
            /* 重复无效心跳不耗尽队列；校时不改计数/BLE仍要补发可信状态。 */
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && runtime.outbox.count==queued);
            frame=heartbeat(0,0,2);
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
            assert(runtime.outbox.count==queued+1);
            assert(tl_lock_outbox_batch(&runtime.outbox.entries[queued],"1.2.0",&after)==1);
            assert(after.messages[0].kind==TL_MQTT_PROPERTY);
            if(queued) assert(!memcmp(&retained,&runtime.outbox.entries[0],sizeof(retained)));
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && runtime.outbox.count==queued+1);
        }
    }
    puts("invalid clock recovery / unchanged count and BLE / retained original source / no repeated status: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL,id);
    assert(command(&cache,id,"setRelockDelay","{\"seconds\":6}")==1 && sends==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    assert(!completed && runtime.control.active && sends==2);
    assert(last_wire[3]==9 && last_wire[6]==0 && last_wire[7]==1 && last_wire[8]==0);
    {
        const unsigned char query[]={0,1,0}; unsigned char encoded[10];
        assert(tl_lock_uart_encode(9,query,sizeof(query),encoded,sizeof(encoded))==10);
        assert(last_size==10 && !memcmp(encoded,last_wire,10));
    }
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && sends==2);
    frame.command=9; frame.payload[0]=5;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
    frame.payload[0]=6;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && completed==1 && !runtime.control.active);
    assert(runtime.journal.entries[0].state==TL_CTL_REPORTED);
    boot(0); tl_command_init(&cache);
    assert(command(&cache,id,"setRelockDelay","{\"seconds\":6}")==1 && sends==2 && strstr(cache.replies[0].json,"SUCCESS"));
    assert(strstr(cache.replies[0].json,"\"output\":{}"));
    puts("delay write / one readback after receipt / mismatch waits / durable empty SUCCESS / reboot no resend: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL,id);
    assert(command(&cache,id,"setLockTime","{}")==1 && sends==1);
    frame=heartbeat(0,0,2);
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed && runtime.control.active);
    frame=heartbeat(0,0,2);
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && completed==1 && !runtime.control.active);
    boot(0); tl_command_init(&cache);
    assert(command(&cache,id,"setLockTime","{}")==1 && sends==1 && strstr(cache.replies[0].json,"SUCCESS"));
    assert(strstr(cache.replies[0].json,"\"output\":{}"));
    puts("time write / ACK alone waits / later observed clock / durable empty SUCCESS / reboot no resend: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL,id);
    assert(command(&cache,id,"setRelockDelay","{\"seconds\":6}")==1);
    fail_send=1; frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && sends==2 && !completed);
    assert(runtime.control.entries[0].state==TL_CTL_UNKNOWN && runtime.journal.entries[0].state==TL_CTL_UNKNOWN);
    frame.command=9; frame.payload[0]=6;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
    fail_send=0; boot(0); tl_command_init(&cache);
    assert(command(&cache,id,"setRelockDelay","{\"seconds\":6}")==1 && sends==2 && !completed && strstr(cache.replies[0].json,"EXECUTION_RESULT_UNKNOWN"));
    puts("partial readback send / late matching value cannot prove result / reboot original write never retried: PASS");
    boot(1); tl_command_init(&cache); tl_client_next_id(NULL,id);
    assert(command(&cache,id,"setLockTime","{}")==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    journal_memory.remaining=0; frame=heartbeat(0,0,2);
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
    journal_memory.remaining=-1; boot(0); tl_command_init(&cache);
    assert(command(&cache,id,"setLockTime","{}")==1 && sends==1 && strstr(cache.replies[0].json,"ACK"));
    puts("clock evidence with journal commit failure / no SUCCESS / reboot retains unknown result without resend: PASS");
    {
        static const struct { uint64_t utc; int offset; unsigned char calendar[6]; } cases[]={
            {1704067200100ULL,-720,{23,12,31,12,0,0}},
            {1709208000100ULL,840,{24,3,1,2,0,0}},
            {4102444799100ULL,840,{100,1,1,13,59,59}}
        };
        unsigned char date[6];
        for(i=0;i<sizeof(cases)/sizeof(cases[0]);++i) {
            now=cases[i].utc; boot(1); runtime.features.lock_utc_offset_minutes=cases[i].offset;
            tl_command_init(&cache); tl_client_next_id(NULL,id);
            assert(command(&cache,id,"setLockTime","{}")==1 && sends==1);
            assert(!memcmp(last_wire+6,cases[i].calendar,6));
        }
        tl_lock_calendar(4107542400u,date); /* 2100-03-01，整百年不是闰年。 */
        assert(!memcmp(date,"\x82\x03\x01\0\0\0",6));
        tl_lock_calendar(0xffffffffu,date);
        assert(!memcmp(date,"\x88\x02\x07\x06\x1c\x0f",6));
    }
    puts("shared calendar / negative and positive offset / leap day / year rollover / 2100 century / uint32 maximum: PASS");
    /* 应用14实物反馈：计数3到4，但新心跳仍Path0/Sta0。
     * 即使额外提供成功A2，也不能据此冒充Path1发生或清除未决OPEN。 */
    for (i=0;i<2;++i) {
        now=1792065340349ULL; boot(1); tl_command_init(&cache);
        frame=heartbeat(0,0,3);
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        tl_client_next_id(NULL,id);
        assert(command(&cache,id,"openLock","{}")==1 && sends==1);
        if (i) {
            frame.command=0xA2; frame.size=1; frame.payload[0]=0;
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
        }
        tick+=2000; now+=2000; frame=heartbeat(0,0,4);
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0) && !completed);
        assert(runtime.heartbeat.unlock_count==4 && runtime.outbox.count==2);
        assert(tl_lock_outbox_batch(&runtime.outbox.entries[1],"1.2.0",&after)==1);
        assert(after.messages[0].kind==0 && strstr(after.messages[0].json,"\"unlockCount\":4"));
        tick+=5001; now+=5001; tl_lock_runtime_poll(&runtime,tick,1,0);
        assert(runtime.journal.entries[0].state==TL_CTL_UNKNOWN && !completed);
        boot(0); tl_command_init(&cache); assert(runtime.unresolved_open);
        assert(command(&cache,id,"openLock","{}")==1 && sends==1 && strstr(cache.replies[0].json,"EXECUTION_RESULT_UNKNOWN"));
        tl_client_next_id(NULL,other);
        assert(command(&cache,other,"openLock","{}")==2 && sends==1);
        assert(strstr(cache.replies[1].json,"PREVIOUS_OPEN_UNRESOLVED"));
    }
    puts("physical Path0 counter change / with or without A2 / property only / durable unknown / no reopen: PASS");
    now=1792065340349ULL; boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,3); assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1);
    tick+=2000; now+=2000; frame=heartbeat(1,1,4);
    assert(tl_lock_runtime_frame(&runtime,&frame,tick,1,0)==1 && completed==1);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[1],"1.2.0",&after)==2);
    assert(after.messages[1].kind==2 && strstr(after.messages[1].json,"REMOTE"));
    puts("same counter and timing with explicit Path1 / remote record and SUCCESS positive control: PASS");
    /* 显式兼容资格：A2、单次新计数和两帧递进UTC共同形成命令关联来源。 */
    now=1792065340349ULL; boot(1); tl_command_init(&cache);
    runtime.features.protocol.verified_operations|=1u<<13;
    frame=heartbeat(0,0,3); assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
    tick+=1000; now+=1000; frame=heartbeat(0,0,4);
    assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0) && !completed);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && !completed);
    tick+=1000; now+=1000; frame=heartbeat(0,0,4);
    assert(tl_lock_runtime_frame(&runtime,&frame,tick,1,0)==1 && completed==1);
    assert(runtime.outbox.count==3 && runtime.journal.entries[0].state==TL_CTL_REPORTED);
    assert(tl_lock_outbox_batch(&runtime.outbox.entries[2],"1.2.0",&after)==2);
    assert(after.messages[1].kind==2 && strstr(after.messages[1].json,"REMOTE"));
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && runtime.outbox.count==3 && completed==1);
    boot(0); tl_command_init(&cache);
    assert(command(&cache,id,"openLock","{}")==1 && sends==1 && strstr(cache.replies[0].json,"SUCCESS"));
    puts("qualified legacy remote / A2 plus two new idle counter frames / durable source before SUCCESS / no reissue: PASS");
    for(i=0;i<15;++i) {
        now=1792065340349ULL; boot(1); tl_command_init(&cache);
        runtime.features.protocol.verified_operations|=TL_CTL_LEGACY_REMOTE_IDLE;
        frame=heartbeat(0,0,3); assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        tl_client_next_id(NULL,id); if(i==11) fail_send=1;
        assert(command(&cache,id,"openLock","{}")==1 && sends==1);
        if(i!=0 && i!=3) {
            frame.command=0xA2; frame.size=1; frame.payload[0]=(unsigned char)(i==1 || i==14);
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
            if(i==14) { frame.payload[0]=0; assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)); }
        }
        if(i==4) {
            frame=heartbeat(3,1,4); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1);
        }
        tick+=1000; now+=1000; frame=heartbeat(0,0,i==2 ? 5 : 4);
        if(i==7) memset(frame.payload+4,0,4);
        if(i==8 || i==9) {
            uint32_t utc=i==8 ? 1792065338u : 1792065347u;
            unsigned j; for(j=0;j<4;++j) frame.payload[j+4]=(unsigned char)(utc>>(8*j));
        }
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        if(i==3) {
            frame.command=0xA2; frame.size=1; frame.payload[0]=0;
            assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
        }
        if(i==5) {
            frame=heartbeat(3,1,4); assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==1);
        }
        tick+=i==10 ? 5001 : 1000; now+=i==10 ? 5001 : 1000;
        if(i==12) queue_memory.remaining=0;
        if(i==13) journal_memory.remaining=0;
        frame=heartbeat(0,0,i==2 ? 5 : 4);
        if(i==6) { uint32_t utc=1792065341u; unsigned j; for(j=0;j<4;++j) frame.payload[j+4]=(unsigned char)(utc>>(8*j)); }
        if(i==7) memset(frame.payload+4,0,4);
        if(i==8 || i==9) {
            uint32_t utc=i==8 ? 1792065338u : 1792065347u;
            unsigned j; for(j=0;j<4;++j) frame.payload[j+4]=(unsigned char)(utc>>(8*j));
        }
        tl_lock_runtime_frame(&runtime,&frame,tick,1,0);
        assert(!completed);
        if(i!=13) {
            unsigned j; tl_lock_batch batch;
            for(j=0;j<runtime.outbox.count && runtime.outbox.ready;++j) {
                if(tl_lock_outbox_batch(&runtime.outbox.entries[j],"1.2.0",&batch)>0) {
                    unsigned k; for(k=0;k<batch.count;++k) assert(!strstr(batch.messages[k].json,"REMOTE"));
                }
            }
        }
        tick+=6000; now+=6000; tl_lock_runtime_poll(&runtime,tick,1,0);
        queue_memory.remaining=journal_memory.remaining=-1; fail_send=0; boot(0);
        assert(runtime.unresolved_open);
    }
    puts("legacy remote negative matrix: absent/negative/late ACK, local PIN interleavings, jump, stale/invalid/future UTC, timeout, partial UART, source/journal write failures: PASS");
    now=1792065340349ULL; boot(1); tl_command_init(&cache);
    runtime.features.protocol.verified_operations|=TL_CTL_LEGACY_REMOTE_IDLE;
    frame=heartbeat(0,0,3); assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
    runtime.outbox.count=TL_OUTBOX_LIMIT-1; tl_client_next_id(NULL,id);
    assert(command(&cache,id,"openLock","{}")==1 && !sends && strstr(cache.replies[0].json,"RECORD_CAPACITY"));
    puts("legacy remote reserves two source slots before UART: PASS");
    {
        tl_outbox_entry originals[TL_OUTBOX_LIMIT]; unsigned original_count;
        now=1792065340349ULL; boot(1); tl_command_init(&cache);
        frame=heartbeat(0,0,3); assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1);
        tick+=1000; now+=1000; frame=heartbeat(0,0,4);
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        tick+=5001; now+=5001; tl_lock_runtime_poll(&runtime,tick,1,0);
        assert(runtime.journal.entries[0].state==TL_CTL_UNKNOWN);
        boot(0); frame=heartbeat(0,0,4); assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0));
        original_count=runtime.outbox.count; memcpy(originals,runtime.outbox.entries,sizeof(originals));
        /* PC维护计划在离线副本调用相同C存储例程；先计数基线，再非成功对账态。 */
        assert(!tl_lock_outbox_reconcile_count(&runtime.outbox,4,(uint32_t)(now/1000)));
        assert(!tl_lock_journal_reconcile_open(&runtime.journal,runtime.journal.entries[0].id,4));
        assert(!completed && sends==1 && runtime.journal.entries[0].state==TL_CTL_RECONCILED);
        assert(runtime.outbox.unlock_count==4 && runtime.outbox.count==original_count);
        assert(!memcmp(originals,runtime.outbox.entries,sizeof(originals)));
        boot(0); tl_command_init(&cache);
        assert(!runtime.unresolved_open && runtime.journal.entries[0].state==TL_CTL_RECONCILED);
        assert(command(&cache,id,"openLock","{}")==1 && sends==1 && strstr(cache.replies[0].json,"COMMAND_EXPIRED"));
        now+=2000; tick+=2000; frame=heartbeat(0,0,4);
        assert(!tl_lock_runtime_frame(&runtime,&frame,tick,1,0)); tl_client_next_id(NULL,other);
        assert(command(&cache,other,"openLock","{}")==2 && sends==2);
    }
    puts("PC offline operator reconciliation / no SUCCESS or old event / sources intact / old ID never reexecutes: PASS");
    reliability_vectors();
    tamper_notices();
    model_migration(argc>2 ? argv[2] : NULL);
    remote_commit_cuts();
    confirmation_cuts();
    timeout_isolation_vectors();
    quarantine_vectors();
    quarantine_bank_vectors();
    {
        static tl_command_cache unknown_cache;
        char uid[37], body[TL_COMMAND_REPLY_LIMIT]; unsigned previous=completed;
        tl_command_init(&unknown_cache);tl_client_next_id(NULL,uid);
        unknown_cache.count=1;strcpy(unknown_cache.replies[0].command_id,uid);
        strcpy(unknown_cache.replies[0].json,"{\"status\":\"ACK\"}");
        assert(tl_command_unknown(&unknown_cache,uid,"2026-10-22T06:00:00Z",tl_client_next_id,NULL)==1);
        assert(strstr(unknown_cache.replies[0].json,"EXECUTION_RESULT_UNKNOWN") && strstr(unknown_cache.replies[0].json,"FAILED"));
        strcpy(body,unknown_cache.replies[0].json);
        assert(tl_command_unknown(&unknown_cache,uid,"2026-10-22T06:00:01Z",tl_client_next_id,NULL)==0);
        assert(tl_command_complete(&unknown_cache,uid,"{}","2026-10-22T06:00:02Z",tl_client_next_id,NULL)==0);
        assert(!strcmp(body,unknown_cache.replies[0].json) && completed==previous);
        assert(tl_command_unknown(&unknown_cache,uid,"bad-time",tl_client_next_id,NULL)<0);
        puts("unknown result reply / immutable terminal / no promotion by late success: PASS");
    }
    return 0;
}
