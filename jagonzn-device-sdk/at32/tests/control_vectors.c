#include "jagonzn_lock_control.h"
#include "jagonzn_cycle_clock.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned sends, reservations, reserve_fails, send_fails;
static unsigned char sent[287];
static size_t sent_size;
static tl_lock_protocol protocol;
static tl_lock_request request;
static tl_lock_control control;
static tl_lock_plan plan, changed;
static tl_uart_frame frame;
static uint64_t now = 1791770000123ULL;

static void id(char out[37], uint64_t time, unsigned suffix)
{
    snprintf(out, 37, "%08x-%04x-7000-8000-%012x",
             (unsigned)(time >> 16), (unsigned)(time & 65535), suffix);
}
static int reserve(void *unused, const char *command_id, const tl_lock_plan *value)
{
    (void)unused; assert(command_id && value); ++reservations; return reserve_fails ? -1 : 0;
}
static int emit(void *unused, const unsigned char *bytes, size_t size)
{
    (void)unused; ++sends; assert(size <= sizeof(sent)); memcpy(sent, bytes, size); sent_size = size;
    return send_fails ? -1 : 0;
}
static void setup(unsigned operation)
{
    memset(&protocol, 0, sizeof(protocol)); memset(&request, 0, sizeof(request));
    memset(&frame, 0, sizeof(frame)); sends = reservations = reserve_fails = send_fails = 0;
    protocol.verified_operations = (1u << TL_CTL_OPERATION_COUNT) - 1;
    protocol.delay_min = 1; protocol.delay_max = 60;
    protocol.buzzer_values = 3; protocol.voices[11 / 8] = 1 << (11 % 8);
    request.operation = operation; tl_lock_control_init(&control, now - 1000);
}
static void heartbeat(unsigned path, unsigned occurred, uint32_t count)
{
    unsigned i;
    memset(&frame, 0, sizeof(frame)); frame.command = 1; frame.size = 22;
    for (i = 0; i < 4; ++i) {
        frame.payload[i] = (unsigned char)(count >> (8 * i));
        frame.payload[i + 4] = (unsigned char)(1791770000u >> (8 * i));
    }
    frame.payload[9] = (unsigned char)(path | occurred << 4);
}
static int begin(const char *command_id, unsigned ticks, uint32_t count)
{
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    return tl_lock_control_begin(&control, command_id, &plan, now, ticks, count, reserve, emit, NULL);
}
static void check_frame(unsigned action)
{
    unsigned i, sum = 0;
    assert(sent_size == 9 && !memcmp(sent, "\x55\xaa\x02\x02\x02\x00\x01", 7) && sent[7] == action);
    for (i = 0; i + 1 < sent_size; ++i) sum += sent[i];
    assert(sent[sent_size - 1] == (unsigned char)sum);
}
int main(void)
{
    char a[37], b[37];
    unsigned operation, i;
    tl_lock_uart parser;
    tl_uart_frame parsed;
    unsigned char wire[287], data[280];
    int length, result;
    /* 实物故障复现：关锁未知不能永久占槽，迟到无ID确认也不能完成新命令。 */
    setup(TL_CTL_CLOSE); id(a, now - 1, 70); id(b, now - 1, 71);
    assert(begin(a, 10, 42) == 1 && sends == 1);
    tl_lock_control_poll(&control, 5011);
    assert(!control.active && control.entries[0].state == TL_CTL_UNKNOWN);
    assert(begin(a, 5012, 42) == 1 && sends == 1);
    request.operation = TL_CTL_OPEN;
    assert(begin(b, 5013, 42) == 2 && sends == 2);
    frame.command = 0xA2; frame.size = 1; frame.payload[0] = 0;
    assert(!tl_lock_control_observe(&control, &frame, 5014));
    assert(control.active == 2 && !control.entries[1].controller_ack);
    heartbeat(1, 1, 43);
    assert(tl_lock_control_observe(&control, &frame, 5015) == 1 && !control.active);
    id(b, now - 1, 72); request.operation = TL_CTL_CLOSE;
    assert(begin(b, 5016, 43) == 3);
    frame.command = 0xA2; frame.size = 1; frame.payload[0] = 0;
    assert(!tl_lock_control_observe(&control, &frame, 5017));
    assert(control.entries[2].state == TL_CTL_PENDING);
    puts("close timeout releases slot / old ID never reissues / late A2 cannot complete new action: PASS");
    setup(TL_CTL_READ_DELAY); id(a, now-1, 73); id(b, now-1, 74);
    assert(begin(a, 10, 0)==1); tl_lock_control_poll(&control, 5011);
    assert(!control.active && begin(b, 5012, 0)==2);
    frame.command=9; frame.size=1; frame.payload[0]=5;
    assert(!tl_lock_control_observe(&control,&frame,5013));
    assert(control.entries[1].state==TL_CTL_PENDING);
    setup(TL_CTL_CANCEL_ALARM); id(a,now-1,75); id(b,now-1,76);
    assert(begin(a,10,0)==1); tl_lock_control_poll(&control,5011);
    assert(!control.active && begin(b,5012,0)==2);
    frame.command=10; frame.size=0;
    assert(!tl_lock_control_observe(&control,&frame,5013) && control.active==2);
    puts("late dedicated delay/cancel replies cannot be reassigned after timeout: PASS");
    id(a, now - 1, 1); id(b, now - 1, 2);

    /* RAM操作位图为0也不能阻止已实现命令；各命令仍独立校验输入。 */
    for (operation = 0; operation < TL_CTL_OPERATION_COUNT; ++operation) {
        setup(operation); protocol.verified_operations = 0;
        protocol.buzzer_values = 0; memset(protocol.voices, 0, sizeof(protocol.voices));
        memcpy(request.secret, "123456", 6);
        if (operation == TL_CTL_SET_DELAY) request.argument = 5;
        memset(&plan, 0xEE, sizeof(plan));
        result = tl_lock_control_plan(&protocol, &request, &plan);
        assert(result != TL_CTL_UNVERIFIED);
        assert(!result && plan.size);
    }
    puts("commands enabled without RAM permission bitmap / input bounds retained: PASS");
    setup(TL_CTL_OPEN); assert(begin(a, 100, 42) == 1 && sends == 1 && reservations == 1); check_frame(1);
#ifdef TL_TX_DIAGNOSTICS
    assert(control.tx_frames == 1 && control.tx_bytes == 9 && (control.tx_last & 0xff) == 2 && ((control.tx_last >> 8) & 0xff) == 9);
#endif
    setup(TL_CTL_CLOSE); assert(begin(a, 100, 42) == 1 && sends == 1 && reservations == 1); check_frame(0);
#ifdef TL_TX_DIAGNOSTICS
    assert(control.tx_frames == 1 && control.tx_bytes == 9 && (control.tx_last & 0xff) == 2 && ((control.tx_last >> 8) & 0xff) == 9);
#endif
    assert(plan.command == 2 && plan.size == 2 && plan.payload[0] == 1 && plan.payload[1] == 0);
    setup(TL_CTL_OPEN); assert(begin(a, 100, 42) == 1 && sends == 1 && reservations == 1); check_frame(1);
    request.operation = TL_CTL_CLOSE; assert(!tl_lock_control_plan(&protocol, &request, &changed));
    puts("open/close wire actions: PASS");

    /* 同ID跨attempt、超时和重复反馈均不得再次发送；内容冲突拒绝。 */
    assert(tl_lock_control_begin(&control, a, &plan, now + 60000, 200, 42, reserve, emit, NULL) == 1);
    assert(sends == 1 && reservations == 1);
    assert(tl_lock_control_begin(&control, a, &changed, now, 200, 42, reserve, emit, NULL) == TL_CTL_CONFLICT);
    assert(tl_lock_control_begin(&control, b, &plan, now, 200, 42, reserve, emit, NULL) == TL_CTL_BUSY);
    frame.command = 0xA2; frame.size = 1;
    assert(!tl_lock_control_observe(&control, &frame, 200) && control.active && control.entries[0].state == TL_CTL_PENDING);
    frame.payload[0] = 1;
    assert(!tl_lock_control_observe(&control, &frame, 250) && control.entries[0].controller_ack == 2);
    heartbeat(3, 1, 43); assert(!tl_lock_control_observe(&control, &frame, 300));
    heartbeat(1, 0, 43); assert(!tl_lock_control_observe(&control, &frame, 300));
    heartbeat(1, 1, 42); assert(!tl_lock_control_observe(&control, &frame, 300));
    heartbeat(1,1,43); frame.payload[4]-=20;
    assert(!tl_lock_control_observe(&control,&frame,300) && control.active);
    heartbeat(1,1,43); frame.payload[4]+=20;
    assert(!tl_lock_control_observe(&control,&frame,300) && control.active);
    heartbeat(1, 1, 43); assert(tl_lock_control_observe(&control, &frame, 300) == 1);
    assert(control.entries[0].observation.result_value == 43 && !control.active && sends == 1);
    assert(!tl_lock_control_observe(&control, &frame, 400));
    puts("replay/conflict/busy/ACK/local-password/actual-remote report: PASS");

    setup(TL_CTL_OPEN); assert(begin(a, 0xFFFFFFF0u, 42) == 1);
    tl_lock_control_poll(&control, 0x00002000u);
    heartbeat(1, 1, 43); assert(!tl_lock_control_observe(&control, &frame, 0x00002001u));
    assert(!control.active && control.entries[0].state == TL_CTL_UNKNOWN);
    /* 结果未知不能在计时器整圈回绕后被迟到发生复活。 */
    assert(!tl_lock_control_observe(&control, &frame, 0x00000010u));
    assert(begin(a, 0x00002002u, 42) == 1 && sends == 1);
    assert(begin(b, 0x00002002u, 42) == 2 && sends == 2);
    puts("timeout/tick wrap/late report/no automatic reissue: PASS");

    setup(TL_CTL_OPEN); reserve_fails = 1;
    assert(begin(a, 1, 42) == TL_CTL_PERSIST_FAILED && !sends && !control.count);
    reserve_fails = 0;
    assert(tl_lock_control_begin(&control, a, &plan, now, 1, 42, NULL, emit, NULL) == TL_CTL_PERSIST_FAILED && !sends);
    send_fails = 1; assert(begin(a, 1, 42) == 1);
    assert(begin(a, 2, 42) == 1 && sends == 1 && control.entries[0].state == TL_CTL_UNKNOWN);
    puts("journal failure/partial send replay: PASS");

    setup(TL_CTL_OPEN); assert(!tl_lock_control_plan(&protocol, &request, &plan));
    id(a, now - 15001, 1);
    assert(tl_lock_control_begin(&control, a, &plan, now, 1, 42, reserve, emit, NULL) == TL_CTL_EXPIRED);
    id(a, now + 1, 1);
    assert(tl_lock_control_begin(&control, a, &plan, now, 1, 42, reserve, emit, NULL) == TL_CTL_EXPIRED);
    id(a, now - 1, 1); tl_lock_control_init(&control, now);
    assert(tl_lock_control_begin(&control, a, &plan, now + 1, 1, 42, reserve, emit, NULL) == TL_CTL_EXPIRED);
    assert(!sends && !reservations);
    tl_lock_control_init(&control, 0);
    assert(tl_lock_control_begin(&control, a, &plan, now, 1, 42, reserve, emit, NULL) == TL_CTL_EXPIRED);
    puts("stale/future/pre-reboot identity rejection: PASS");

    setup(TL_CTL_READ_DELAY); assert(begin(b, 10, 42) == 1 && !reservations);
    assert(sent_size == 10 && sent[3] == 9 && sent[6] == 0 && sent[7] == 1 && sent[8] == 0);
    frame.command = 0xA2; frame.size = 1; assert(!tl_lock_control_observe(&control, &frame, 20));
    frame.command = 9; frame.size = 2; assert(!tl_lock_control_observe(&control, &frame, 20));
    frame.size = 1; frame.payload[0] = 15;
    assert(tl_lock_control_observe(&control, &frame, 20) == 1 && control.entries[0].observation.result_value == 15);
    setup(TL_CTL_SET_DELAY);
    for (i = 0; i < 257; ++i) {
        request.argument = i; result = tl_lock_control_plan(&protocol, &request, &plan);
        assert((result == 0) == (i <= 255));
    }
    request.argument = 60; assert(!tl_lock_control_plan(&protocol, &request, &plan));
    assert(plan.payload[0] == 1 && plan.payload[1] == 1 && plan.payload[2] == 60);
    assert(begin(b,10,42)==1);
    frame.command=0xA2;frame.size=1;frame.payload[0]=1;
    assert(!tl_lock_control_observe(&control,&frame,20) && control.active);
    frame.payload[0]=0;
    assert(tl_lock_control_observe(&control,&frame,21)==3 && control.active);
    assert(control.entries[0].state==TL_CTL_PENDING);
    assert(begin(b,22,42)==1 && sends==1);
    assert(!tl_lock_control_observe(&control,&frame,23));
    frame.command=9; frame.payload[0]=59;
    assert(!tl_lock_control_observe(&control,&frame,24));
    frame.payload[0]=60;
    assert(tl_lock_control_observe(&control,&frame,25)==1 && !control.active);
    puts("typed query/qualified delay range/no truncation: PASS");

    setup(TL_CTL_BUZZER); request.argument = 2;
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.argument = 1; assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.command == 4);
    request.argument = 32; assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.argument = 256; assert(tl_lock_control_plan(&protocol, &request, &plan) == TL_LOCK_INVALID);
    setup(TL_CTL_VOICE); request.argument = 11;
    assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.payload[0] == 11);
    request.argument = 12; assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.argument = 256; assert(tl_lock_control_plan(&protocol, &request, &plan) == TL_LOCK_INVALID);
    setup(TL_CTL_CANCEL_ALARM); assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.payload[0] == 2);
    setup(TL_CTL_FACTORY); assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.command == 8 && plan.payload[0] == 1);
    puts("buzzer/voice/board alarm/factory opcode bounds: PASS");

    setup(TL_CTL_PASSWORD); request.user_id = 7; request.enabled = 1; memcpy(request.secret, "001234", 6);
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    assert(plan.command == 17 && plan.size == 22 && plan.payload[0] == 7 && plan.payload[2] == 1 &&
           plan.payload[3] == 0 && plan.payload[4] == 4 && plan.payload[5] == 0xD2 && plan.payload[6] == 0);
    request.secret[5] = 'x'; assert(tl_lock_control_plan(&protocol, &request, &plan) == TL_LOCK_INVALID);
    request.operation = TL_CTL_CARD; memcpy(request.card, "\x00\x12\x34\xab", 4);
    assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.payload[2] == 2 && !memcmp(plan.payload + 3, request.card, 4));
    request.user_id = 256; assert(tl_lock_control_plan(&protocol, &request, &plan) == TL_LOCK_INVALID);
    request.user_id = 255; assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.user_id = 1; request.week_time[0] = 24;
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.week_time[0] = 0; memcpy(request.date_time, "\x18\x02\x1d\x00\x00\x19\x01\x01\x00\x00", 10);
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.date_time[0] = 25; assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.date_time[0] = 24; request.date_time[5] = 23;
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    setup(TL_CTL_REMOVE_PASSWORD); request.user_id = 254;
    assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.payload[0] == 1 && plan.payload[1] == 254);
    request.operation = TL_CTL_REMOVE_CARD;
    assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.payload[0] == 2);
    puts("password/card packing/window/calendar/removal boundaries: PASS");

    setup(TL_CTL_TIME); memcpy(request.calendar, "\x18\x02\x1d\x17\x3b\x3b", 6);
    assert(!tl_lock_control_plan(&protocol, &request, &plan) && plan.size == 6 && plan.command == 3);
    request.calendar[0] = 25; assert(!tl_lock_control_plan(&protocol, &request, &plan));
    request.calendar[0] = 24; request.calendar[5] = 60;
    assert(!tl_lock_control_plan(&protocol, &request, &plan));
    puts("calendar bytes forwarded without firmware business policy: PASS");
    for(i=0;i<5;++i) {
        unsigned k; uint32_t observed;
        setup(TL_CTL_TIME); memcpy(request.calendar,"\x1a\x0a\x0c\x00\x00\x00",6);
        assert(begin(a,0xfffffff0u,42)==1);
        heartbeat(0,0,42);
        assert(!tl_lock_control_observe(&control,&frame,0xfffffff1u));
        frame.command=0xA2; frame.size=1; frame.payload[0]=i==0 ? 1 : 0;
        assert(!tl_lock_control_observe(&control,&frame,0xfffffff2u) && control.active);
        heartbeat(0,0,42);
        observed=i==2 ? 1703675933u : i==3 ? 1791770020u : 1791770000u;
        for(k=0;k<4;++k) frame.payload[4+k]=(unsigned char)(observed>>(8*k));
        result=tl_lock_control_observe(&control,&frame,i==4 ? 0x1380u : 0x10u);
        assert((result==1)==(i==1));
        assert(sends==1);
        if(i==4) assert(control.entries[0].state==TL_CTL_UNKNOWN);
    }
    puts("time post-ACK observation / rejected ACK / old or future clock / tick wrap / late source refused: PASS");
    setup(TL_CTL_SET_DELAY); request.argument=5;
    protocol.verified_operations=1u<<TL_CTL_SET_DELAY;
    assert(!tl_lock_control_plan(&protocol,&request,&plan));
    protocol.verified_operations|=1u<<TL_CTL_READ_DELAY;
    assert(begin(a,10,42)==1);
    frame.command=9; frame.size=1; frame.payload[0]=5;
    assert(tl_lock_control_observe(&control,&frame,11)==3 && control.active);
    assert(tl_lock_control_observe(&control,&frame,12)==1 && !control.active);
    puts("delay result needs qualified readback / first 09 is receipt only / subsequent matching value: PASS");

    /* 历史未决动作使通用ACK不可关联；延时设置超时后，迟到的09也不能冒充新读回。 */
    setup(TL_CTL_SET_DELAY); request.argument=30;
    assert(!tl_lock_control_plan(&protocol,&request,&plan));
    tl_lock_control_uncertain(&control,TL_CTL_OPEN);
    assert(begin(a,100,42)==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_control_observe(&control,&frame,101) && control.active);
    tl_lock_control_poll(&control,5101);
    assert(!control.active && control.entries[0].state==TL_CTL_UNKNOWN &&
           (control.reply_taint&TL_CTL_TAINT_DELAY));
    request.operation=TL_CTL_READ_DELAY;
    assert(!tl_lock_control_plan(&protocol,&request,&plan));
    id(a,now-1,2); assert(begin(a,5200,42)==2);
    frame.command=9; frame.size=1; frame.payload[0]=30;
    assert(!tl_lock_control_observe(&control,&frame,5201) && control.active);
    tl_lock_control_poll(&control,10201);
    assert(!control.active && control.entries[1].state==TL_CTL_UNKNOWN);
    puts("unresolved action isolates ACK / uncertain delay write isolates later readback: PASS");

    /* 通用帧长度上限、全部输出不足容量、接收ACK/query分片及坏校验。 */
    memset(data, 0x55, sizeof(data));
    for (i = 0; i < sizeof(wire); ++i) assert(tl_lock_uart_encode(14, data, 280, wire, i) < 0);
    assert(tl_lock_uart_encode(14, data, 280, wire, sizeof(wire)) == 287);
    assert(tl_lock_uart_encode(14, data, 281, wire, sizeof(wire)) < 0);
    data[0] = 0; length = tl_lock_uart_encode(0xA2, data, 1, wire, sizeof(wire)); wire[2] = 1; --wire[length - 1];
    tl_lock_uart_init(&parser);
    for (i = 0; i < (unsigned)length; ++i) {
        result = tl_lock_uart_frame_byte(&parser, wire[i], i, &parsed);
        assert(result == (i + 1 == (unsigned)length ? 1 : 0));
    }
    assert(parsed.command == 0xA2 && parsed.size == 1 && parsed.payload[0] == 0);
    wire[length - 1] ^= 1;
    for (i = 0; i < (unsigned)length; ++i) result = tl_lock_uart_frame_byte(&parser, wire[i], 20 + i, &parsed);
    assert(result < 0);
    data[0] = 60; length = tl_lock_uart_encode(9, data, 1, wire, sizeof(wire)); wire[2] = 1; --wire[length - 1];
    for (i = 0; i < (unsigned)length; ++i) result = tl_lock_uart_frame_byte(&parser, wire[i], 40 + i, &parsed);
    assert(result == 1 && parsed.command == 9 && parsed.payload[0] == 60);
    puts("UART bounds/direction/ACK/query/fragments/checksum: PASS");

    {
        const unsigned char mac[6] = {0x70,0x19,0x88,0x8E,0xA8,0x27};
        const unsigned char ip[4] = {192,168,1,99};
        unsigned char invalid_mac[6] = {0};
        length = tl_lock_uart_network_heartbeat(mac, ip, 18884, 22, 1, 1, 1, wire, sizeof(wire));
        assert(length == 23 && wire[3] == 1 && wire[4] == 16 && wire[5] == 0 && wire[6] == 3);
        assert(wire[7] == 1 && wire[8] == 1 && !memcmp(wire + 9, mac, 6));
        assert(!memcmp(wire + 15, ip, 4) && wire[19] == (18884 & 255) && wire[20] == (18884 >> 8) && wire[21] == 22);
        for (i = 0; i < 23; ++i)
            assert(tl_lock_uart_network_heartbeat(mac, ip, 18884, 22, 1, 1, 1, wire, i) < 0);
        assert(tl_lock_uart_network_heartbeat(mac, ip, 18884, 22, 1, 0, 0, wire, sizeof(wire)) < 0);
        assert(tl_lock_uart_network_heartbeat(invalid_mac, ip, 18884, 22, 1, 1, 0, wire, sizeof(wire)) < 0);
        invalid_mac[0] = 1;
        assert(tl_lock_uart_network_heartbeat(invalid_mac, ip, 18884, 22, 1, 1, 0, wire, sizeof(wire)) < 0);
        assert(tl_lock_uart_network_heartbeat(mac, ip, 0, 22, 0, 1, 0, wire, sizeof(wire)) == 23 && wire[6] == 0);
    }
    puts("16-byte heartbeat/MAC identity/flags/port/unknown source bounds: PASS");

    setup(TL_CTL_READ_DELAY);
    for (i = 0; i < TL_CTL_CACHE_SIZE; ++i) {
        id(a, now - 1, i + 1); assert(begin(a, 100 + i, 42) == (int)i + 1);
        frame.command = 9; frame.size = 1;
        assert(tl_lock_control_observe(&control, &frame, 110 + i) == 1);
    }
    id(a, now - 1, TL_CTL_CACHE_SIZE + 1); assert(begin(a, 200, 42) == TL_LOCK_FULL);
    assert(sends == TL_CTL_CACHE_SIZE);
    puts("cache full preserves accepted identities: PASS");
    setup(TL_CTL_READ_DELAY); assert(!tl_lock_control_plan(&protocol,&request,&plan));
    control.clock_uncertainty_ms=1000; id(a,now+1000,1);
    assert(begin(a,200,42)==1);
    setup(TL_CTL_READ_DELAY); assert(!tl_lock_control_plan(&protocol,&request,&plan));
    control.clock_uncertainty_ms=1000; id(a,now+1001,1);
    assert(begin(a,200,42)==TL_CTL_EXPIRED && !sends);
    setup(TL_CTL_READ_DELAY); assert(!tl_lock_control_plan(&protocol,&request,&plan));
    id(a,now-15001,1); assert(begin(a,200,42)==TL_CTL_EXPIRED && !sends);
    puts("explicit clock uncertainty / future boundary / stale UUID7 refused: PASS");
    setup(TL_CTL_CLOSE); id(a,now-1,1); assert(begin(a,200,42)==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(tl_lock_control_observe(&control,&frame,201)==1 && !control.active && control.entries[0].state==TL_CTL_REPORTED);
    assert(control.entries[0].observation.result_value==0);
    setup(TL_CTL_CLOSE); send_fails=1; assert(begin(a,200,42)==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=0;
    assert(!tl_lock_control_observe(&control,&frame,201) && control.active && control.entries[0].state==TL_CTL_UNKNOWN);
    setup(TL_CTL_CLOSE); assert(begin(a,200,42)==1);
    frame.command=0xA2; frame.size=1; frame.payload[0]=1;
    assert(!tl_lock_control_observe(&control,&frame,201) && control.active && control.entries[0].state==TL_CTL_PENDING);
    frame.payload[0]=0;
    assert(!tl_lock_control_observe(&control,&frame,202) && control.active && control.entries[0].controller_ack==2);
    puts("close RT_OK reports controller command success / negative and partial-send ACK never release unknown action: PASS");
    {
        tl_cycle_clock clock={0xFFFFFF00u,143999,144000};
        uint64_t elapsed=143999;
        uint32_t current=clock.last, total=0;
        const uint32_t gaps[]={1,143999,144000,720000000,0xFFFFFFFEu,123456,0};
        for(i=0;i<sizeof(gaps)/sizeof(gaps[0]);++i) {
            current+=gaps[i]; elapsed+=gaps[i]; total+=tl_cycle_clock_advance(&clock,current);
            assert(total==elapsed/144000 && clock.remainder==elapsed%144000);
        }
    }
    puts("hardware cycle arithmetic / Flash interrupt gap / counter wrap / fraction overflow: PASS");
    return 0;
}
