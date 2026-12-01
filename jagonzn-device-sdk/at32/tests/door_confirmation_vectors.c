/* JT808式门磁确认边界：仅同一次待决OPEN/CLOSE、方向匹配、5秒内且门磁事件已耐久落盘时完成。
 * 不把ACK、门态本身或超时后的迟到跃迁当成成功；测试不接触平台或实物。 */
#define main original_runtime_vectors_main
#include "runtime_vectors.c"
#undef main

int main(void)
{
    char id[37];
    tl_uart_frame frame;
    tl_command_cache cache;
    /* 开锁：门关基线，命令后门磁变开。 */
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    tl_lock_runtime_poll(&runtime,++tick,1,1);
    assert(completed==1 && !strcmp(completed_id,id) && !strcmp(completed_output,"{\"unlockCount\":10}"));
    assert(runtime.journal.entries[0].state==TL_CTL_REPORTED);
    /* 关锁：门开基线，命令后门磁变关。 */
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,1));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"closeLock","{}")==1 && sends==1);
    tl_lock_runtime_poll(&runtime,++tick,1,0);
    assert(completed==1 && !strcmp(completed_id,id) && !strcmp(completed_output,"{}"));
    assert(runtime.journal.entries[0].state==TL_CTL_REPORTED);
    /* 基线相反时不发送。 */
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,1));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1 && sends==0 &&
        strstr(cache.replies[0].json,"STATE_UNAVAILABLE"));
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"closeLock","{}")==1 && sends==0 &&
        strstr(cache.replies[0].json,"STATE_UNAVAILABLE"));
    /* ACK/Path1本身不完成。 */
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0) && completed==0);
    frame=heartbeat(1,1,11); (void)tl_lock_runtime_frame(&runtime,&frame,++tick,1,0); assert(completed==0);
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,1));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"closeLock","{}")==1 && sends==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,1) && completed==0);
    /* 9秒窗口内仍接受；超过窗口的迟到门磁跃迁不完成。 */
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    tl_lock_runtime_poll(&runtime,tick+6000,1,1);
    assert(completed==1 && !strcmp(completed_id,id));
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,10); assert(!tl_lock_runtime_frame(&runtime,&frame,++tick,1,0));
    tl_client_next_id(NULL,id); assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    tl_lock_runtime_poll(&runtime,tick+10000,1,1);
    assert(completed==0);
    puts("door confirmation: baseline direction, 9s fresh transition, durable event, ACK-only and late transition refused: PASS");
    return 0;
}
