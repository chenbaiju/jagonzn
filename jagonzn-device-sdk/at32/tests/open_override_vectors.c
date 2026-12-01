/* 仅验证布局4取证候选的一次性OPEN覆盖边界；复用真实运行层宿主端口。
 * 该构建选项不是生产默认行为，测试不发送实物命令。 */
#define main original_runtime_vectors_main
#include "runtime_vectors.c"
#undef main

int main(void)
{
    tl_uart_frame frame;
    tl_command_cache cache;
    char id[37], other[37];
    now=1791770000000ULL; tick=1000; id_counter=0;
    boot(1); tl_command_init(&cache);
    frame=heartbeat(0,0,5);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==0);
    tl_client_next_id(NULL,id); fail_send=1;
    assert(command(&cache,id,"openLock","{}")==1 && sends==1);
    boot(0); tl_command_init(&cache);
    frame=heartbeat(0,0,6);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==0);
    assert(runtime.unresolved_open==1 && runtime.journal_open_count==1);
    /* 首次新ID可越过单个历史OPEN一次。 */
    tl_client_next_id(NULL,other);
    assert(command(&cache,other,"openLock","{}")==1 && sends==2);
    assert(runtime.test_open_override_used==1 && runtime.journal_open_count==2);
    /* 同一启动内再次新ID仍被拒绝；旧ID重放也不得发送。 */
    tl_client_next_id(NULL,id);
    {
        int rc=command(&cache,id,"openLock","{}");
        assert(rc>0 && sends==2 && cache.count>1 &&
               strstr(cache.replies[1].json,"PREVIOUS_OPEN_UNRESOLVED"));
    }
    /* 重启后已有两条OPEN，覆盖入口自动关闭。 */
    boot(0); tl_command_init(&cache);
    frame=heartbeat(0,0,7);
    assert(tl_lock_runtime_frame(&runtime,&frame,++tick,1,0)==0);
    assert(runtime.journal_open_count==2);
    tl_client_next_id(NULL,other);
    assert(command(&cache,other,"openLock","{}")>0 && sends==2 &&
           strstr(cache.replies[0].json,"PREVIOUS_OPEN_UNRESOLVED"));
    puts("one-shot open override: single new ID allowed, same-boot replay refused, reboot closes override: PASS");
    return 0;
}
