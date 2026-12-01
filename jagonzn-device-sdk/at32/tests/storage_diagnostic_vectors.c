/* 复用真实运行层宿主端口，仅隔离执行诊断的限流与失败关闭向量。 */
#define main original_runtime_vectors_main
#include "runtime_vectors.c"
#undef main

#ifdef TL_STACK_WATERMARK
uint32_t tl_board_stack_written(void) { return 4096; }
#endif
int main(void)
{
    static memory archive_memory,overflow_memory,before_main,before_archive,before_overflow;
    tl_journal_storage archive={read_page,erase_page,write_page,NULL,&archive_memory};
    tl_journal_storage overflow={read_page,erase_page,write_page,NULL,&overflow_memory};
    unsigned before,offset;tl_lock_bank_status states[3];char expected[128];unsigned char encoded[600];int length;
    boot(1);memset(&archive_memory,255,sizeof(archive_memory));memset(&overflow_memory,255,sizeof(overflow_memory));
    archive_memory.remaining=overflow_memory.remaining=-1;archive_memory.fail_read=overflow_memory.fail_read=0;
    assert(!tl_lock_outbox_reserves(&runtime.outbox,&archive,&overflow));
    assert(!tl_lock_outbox_bank_status(&runtime.outbox,states));
    snprintf(expected,sizeof(expected),"main=%u/%lu archive=%u/%lu overflow=%u/%lu",
        states[0].count,(unsigned long)states[0].generation,states[1].count,(unsigned long)states[1].generation,
        states[2].count,(unsigned long)states[2].generation);
    before_main=queue_memory;before_archive=archive_memory;before_overflow=overflow_memory;
#ifdef TL_COMMAND_FORENSICS
    tl_board_uart[7]=7; tl_board_uart[8]=1;
    runtime.journal.generation=17; runtime.journal.count=3;
    runtime.journal.entries[0].state=TL_CTL_PENDING;
    runtime.journal.entries[1].state=TL_CTL_UNKNOWN; runtime.journal.entries[1].operation=TL_CTL_OPEN;
    runtime.journal.entries[2].state=TL_CTL_UNKNOWN; runtime.journal.entries[2].operation=TL_CTL_CLOSE;
    runtime.control.reply_taint=3;
#endif
#ifdef TL_UART_DIAGNOSTICS
    tl_board_uart[0]=11; tl_board_uart[1]=8; tl_board_uart[7]=7; tl_board_uart[2]=2;
    tl_board_uart[9]=(1u<<16)|3u; tl_board_uart[10]=(2u<<16)|4u;
    tl_board_uart[11]=(3u<<16)|1u; tl_board_uart[12]=(2u<<16)|1u;
    tl_board_uart[13]=(5u<<16)|6u; tl_board_uart[14]=0x0cu|(1u<<8)|(1u<<24);
    tl_board_uart[15]=9876;
#endif
    tick=runtime.diagnostic_due;tl_lock_runtime_poll(&runtime,tick,0,0);
    assert(runtime.diagnostic_sequence==1 && last_message.kind==TL_MQTT_RUNTIME_LOG && pending);
    assert(strstr(last_message.json,"\"bootId\":\"23232323-2323-4323-8323-232323232323\""));
    assert(strstr(last_message.json,"\"sequence\":\"1\"") && strstr(last_message.json,"\"occurredAt\":null"));
    assert(strstr(last_message.json,expected));
#ifdef TL_STACK_WATERMARK
    assert(strstr(last_message.json,"stackWritten=4096"));
#endif
#ifdef TL_COMMAND_FORENSICS
    assert(strstr(last_message.json,"journal=17/3/1/2/1 taint=3 ack=7/1"));
#endif
#ifdef TL_UART_DIAGNOSTICS
    assert(strstr(last_message.json,"uart=f11/h8/a7 fr=2 unk=4 crc=3 dir=1 len=2 sta=1 p8=1/2 p5=6 up=3 last=12/1/1@9876"));
#endif
    length=tl_lock_message_encode(&last_message,encoded,sizeof(encoded),"project","device",17,0);
    assert(length>0 && encoded[0]==0x32);
    offset=1;while(encoded[offset++]&128)assert(offset<5);
    assert(((unsigned)encoded[offset]<<8|encoded[offset+1])==strlen("tc/v1/project/device/up/log"));
    assert(!memcmp(encoded+offset+2,"tc/v1/project/device/up/log",strlen("tc/v1/project/device/up/log")));
    assert(!memcmp(&before_main,&queue_memory,sizeof(memory)) && !memcmp(&before_archive,&archive_memory,sizeof(memory)) &&
           !memcmp(&before_overflow,&overflow_memory,sizeof(memory)));
    before=published;pending=0;tl_lock_runtime_poll(&runtime,++tick,0,0);assert(published==before);
    tick=runtime.diagnostic_due;pending=1;tl_lock_runtime_poll(&runtime,tick,0,0);assert(published==before);
#ifdef TL_COMMAND_FORENSICS
    pending=0;runtime.journal.ready=0;tick=runtime.diagnostic_due;
    tl_lock_runtime_poll(&runtime,tick,0,0);assert(published==before && runtime.diagnostic_sequence==1);
    runtime.journal.ready=1;runtime.journal.count=TL_JOURNAL_LIMIT+1;tick=runtime.diagnostic_due;
    tl_lock_runtime_poll(&runtime,tick,0,0);assert(published==before && runtime.diagnostic_sequence==1);
    runtime.journal.count=3;
#endif
    pending=0;archive_memory.fail_read=1;tick=runtime.diagnostic_due;tl_lock_runtime_poll(&runtime,tick,0,0);
    assert(published==before && runtime.diagnostic_sequence==1 && runtime.errors);
    puts("storage diagnostic log: valid boot UUID, sequence/uptime, bounded frequency, IO fail closed, no persistence writes: PASS");
    return 0;
}
