/*
 * 文件实现概述：L2A 层锁控 UART 串口帧状态机、心跳/记录编解码及分类诊断实现。
 * 核心协议与状态机细节：
 * 1. 线帧格式：55 AA | 方向(1=锁控->网口, 2=网口->锁控) | 命令码 | 小端2字节长度(<=280) |
 *    负载 | 8位无符号累加校验和（覆盖帧头至负载末尾）。
 * 2. 50ms 帧内空洞截断：相邻两字节间隔 > 50ms 时丢弃未完成帧或跳过状态，记组帧错误，防止粘包错拼。
 * 3. 已知上行命令白名单：0x01(22B 心跳)、0xA2(1B 通用ACK)、0x09(1B 延时回复)、0x0A(0..1B 取消报警)；
 *    未知命令不缓存负载，通过 skip 高位 0x8000 边跳过边累加校验并记录元数据至诊断字 14/15。
 * 4. Path/Sta -> 16 字节原始记录类型映射：
 *    Path 1->11(REMOTE), 2->10(DYNAMIC_PASSWORD), 3->14(LOCAL_PASSWORD), 4->12(MF_CARD),
 *    6->13(密码试错告警), 7->15(异常开门告警，仅门开有效)；Path 5 与 Path 8 Sta2 仅做诊断计数；
 *    Path 8 Sta1 由 tl_lock_uart_tamper 单独构造防拆原件。
 * 5. 16 字节记录校验：CRC-8/MAXIM（反射多项式 0x8C，覆盖前 15 字节）。
 */
#include "jagonzn_lock_uart.h"
#include <string.h>

/* 单写者固定的分类计数；不保存负载。16位分区按饱和计数，避免回绕掩盖异常。 */
volatile uint32_t tl_board_uart[TL_UART_DIAGNOSTIC_WORDS];

/* 将 tl_board_uart[word] 中位于 bit [shift .. shift+15] 的 16 位无符号计数器饱和加 1。 */
static void bump(unsigned word, unsigned shift)
{
    uint32_t value = tl_board_uart[word];
    unsigned count = (unsigned)((value >> shift) & 0xffffu);
    if (count == 0xffffu) return;
    tl_board_uart[word] = (value & ~(0xffffu << shift)) | ((uint32_t)(count + 1) << shift);
}

/*
 * 对已校验的 0x01 心跳帧按原始 Path/Sta 进行诊断分类统计：
 * 只记录原始 Path/Sta 分类，不把 Sta2 或 Path5 解释成业务事件。
 */
static void note_heartbeat(const tl_uart_frame *frame)
{
    unsigned path = frame->payload[9] & 15u, sta = frame->payload[9] >> 4;
    tl_board_uart[5] = path | sta << 4;
    /* BLE 仅允许 0/1；普通 Path 的 Sta 上限为 1，仅 Path 8 允许 Sta 达 2。 */
    if (frame->payload[8] > 1 || sta > (path == 8 ? 2u : 1u)) { bump(11, 0); return; }
    if (path == 8 && sta == 1) { bump(12, 0); return; }
    if (path == 8 && sta == 2) { bump(12, 16); return; }
    if (path == 5) { bump(13, 0); return; }
    /* Path0/Sta0是已核实空闲心跳；其余未定义组合只记分类，不生成业务事实。 */
    if (path > 8 || (path == 0 && sta != 0)) bump(11, 16);
}

/* 从小端 4 字节序列读取无符号 32 位整数。 */
static uint32_t little32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* 将无符号 32 位整数按小端序写入 4 字节缓冲区。 */
static void write32(unsigned char *p, uint32_t value)
{
    unsigned i;
    for (i = 0; i < 4; ++i) p[i] = (unsigned char)(value >> (i * 8));
}

/* 清零串口逐字节解析状态机。 */
void tl_lock_uart_init(tl_lock_uart *source)
{
    if (source) memset(source, 0, sizeof(*source));
}

/*
 * 逐字节串口帧状态机：
 * 1. 检测 50ms 帧内间隔空洞，超限则截断残留帧或跳过计数；
 * 2. 若处于 skip 跳过模式（方向错/长度错/未知命令），消耗负载及校验字节，
 *    对未知命令（bit 15 置位）边跳过边累加并在末字节核验校验和；
 * 3. 同步 0x55 0xAA 帧头（若 0x55 后跟非 0xAA，且新字节恰为 0x55，保留为新帧头起点）；
 * 4. 收满 6 字节帧头后校验长度上限（<=280）、方向（==1）及命令/长度白名单；
 * 5. 收满 length + 7 字节后验证前 length + 6 字节 8 位累加和，通过后拷贝输出并更新诊断字。
 */
int tl_lock_uart_frame_byte(tl_lock_uart *source, unsigned char byte, uint32_t now, tl_uart_frame *out)
{
    unsigned length, i, sum;
    if (!source || !out) return TL_LOCK_INVALID;
    if ((uint32_t)(now - source->last_tick) > 50) {
        /* 采样空洞截断未完成帧；只记组帧错误，不凭残片生成业务事实。 */
        if (source->used || source->skip) bump(2, 0);
        source->used = source->skip = 0;
    }
    source->last_tick = now;
    if (source->skip) {
        unsigned checked = source->skip & 0x8000u;
        unsigned left = source->skip & 0x7fffu;
        if (left <= 1) {
            /* 未知帧跳过负载但核验末尾校验和；不保存负载。 */
            if (checked) {
                if ((unsigned char)source->skip_sum == byte) tl_board_uart[14] |= 0x01000000u;
                else bump(9, 0);
            }
            source->skip = 0;
        } else {
            source->skip_sum += byte;
            source->skip = checked | (left - 1);
        }
        return 0;
    }
    /* 等待帧头首字节 0x55；非 0x55 字节直接丢弃。 */
    if (!source->used) {
        if (byte == 0x55) source->frame[source->used++] = byte;
        return 0;
    }
    /* 等待帧头次字节 0xAA；连续 0x55 0x55 场景保留第二个 0x55 作为新帧头首字节。 */
    if (source->used == 1 && byte != 0xAA) {
        bump(2, 0);
        source->used = byte == 0x55 ? 1 : 0; return 0;
    }
    if (source->used >= sizeof(source->frame)) { bump(2, 0); source->used = 0; return TL_LOCK_INVALID; }
    source->frame[source->used++] = byte;
    /* 收齐 6 字节帧头：[0..1]=55 AA, [2]=方向, [3]=命令, [4..5]=小端负载长度。 */
    if (source->used == 6) {
        length = (unsigned)source->frame[4] | (unsigned)source->frame[5] << 8;
        /* 超过协议最大负载 280B 视为伪帧头，立即报错复位而非盲目跳过。 */
        if (length > 280) { bump(2, 0); source->used = 0; return TL_LOCK_INVALID; }
        /* 仅接受方向 1（锁控板 -> 网口板）；方向不符记诊断字 9 高 16 位并跳过负载+1B 校验。 */
        if (source->frame[2] != 1) {
            bump(9, 16); source->used = 0; source->skip = length + 1; return 0;
        }
        if (source->frame[3] == 1) {
            /* 心跳命令 0x01 固定 22 字节负载；长度不符记诊断字 10 高 16 位并整帧跳过。 */
            if (length != 22) { bump(10, 16); source->used = 0; source->skip = length + 1; return 0; }
        } else if (source->frame[3] == 0xA2 || source->frame[3] == 9 || source->frame[3] == 10) {
            /* 已知控制回复白名单：0xA2 须 1B、0x09 须 1B、0x0A 须 0B 或 1B。 */
            if (!((source->frame[3] == 0xA2 && length == 1) ||
                  (source->frame[3] == 9 && length == 1) ||
                  (source->frame[3] == 10 && length <= 1))) {
                bump(10, 16); source->used = 0; source->skip = length + 1; return 0;
            }
        } else {
            /* 未知命令只保留命令/长度/tick元数据，并校验其自身校验和。 */
            bump(10, 0);
            tl_board_uart[14] = source->frame[3] | (length << 8);
            tl_board_uart[15] = now;
            sum = 0;
            for (i = 0; i < 6; ++i) sum += source->frame[i];
            source->skip_sum = sum;
            source->skip = 0x8000u | (length + 1);
            source->used = 0;
            return 0;
        }
    }
    if (source->used < 7) return 0;
    length = (unsigned)source->frame[4] | (unsigned)source->frame[5] << 8;
    if (source->used != length + 7) return 0;
    /* 已收齐整帧（6B 头 + length 负载 + 1B 校验）：先复位 used 再做 8 位累加校验。 */
    source->used = 0;
    sum = 0;
    for (i = 0; i < length + 6; ++i) sum += source->frame[i];
    if ((unsigned char)sum != byte) { bump(9, 0); return TL_LOCK_INVALID; }
    memset(out, 0, sizeof(*out));
    out->command = source->frame[3]; out->size = length;
    memcpy(out->payload, source->frame + 6, length);
    /* 更新有效帧与命令分类诊断字。 */
    bump(0, 0);
    if (out->command == 1) { bump(1, 0); note_heartbeat(out); }
    else if (out->command == 0xA2) {
        bump(7, 0);
        tl_board_uart[8] = out->size == 1 ? out->payload[0] : UINT32_MAX;
    } else bump(13, 16);
    return 1;
}

/*
 * 解码 22 字节锁控心跳负载：
 * [0..3] unlock_count(LE)、[4..7] utc(LE)、[8] ble(0/1)、
 * [9] path(低4位) 与 occurred/sta(高4位)、[10] password_index、
 * [11..14] card(4B 大端线序)、[15..20] ble_mac(6B)、[21] version。
 */
int tl_lock_uart_heartbeat(const tl_uart_frame *frame, tl_uart_heartbeat *out)
{
    const unsigned char *p;
    if (!frame || !out || frame->command != 1 || frame->size != 22) return TL_LOCK_INVALID;
    p = frame->payload;
    if (p[8] > 1 || (p[9] >> 4) > ((p[9] & 15)==8 ? 2u : 1u)) return TL_LOCK_INVALID;
    memset(out, 0, sizeof(*out));
    out->unlock_count = little32(p); out->utc = little32(p + 4);
    out->ble = p[8]; out->path = p[9] & 15; out->occurred = p[9] >> 4;
    out->password_index = p[10]; memcpy(out->card, p + 11, 4);
    memcpy(out->ble_mac, p + 15, 6); out->version = p[21];
    return 1;
}

/* 逐字节喂入串口流并在解析到 0x01 帧时进一步解码为 tl_uart_heartbeat；其他有效帧返回 0。 */
int tl_lock_uart_byte(tl_lock_uart *source, unsigned char byte, uint32_t now, tl_uart_heartbeat *out)
{
    tl_uart_frame frame;
    int result;
    if (!out) return TL_LOCK_INVALID;
    result = tl_lock_uart_frame_byte(source, byte, now, &frame);
    if (result != 1 || frame.command != 1) return result < 0 ? result : 0;
    return tl_lock_uart_heartbeat(&frame, out);
}

/*
 * 封装网口板发往锁控板的下行帧：
 * [0..1]=0x55 0xAA, [2]=2(网口->锁控), [3]=command, [4..5]=小端 length,
 * [6..6+length-1]=payload, [6+length]=前段全部字节 8 位累加和。
 */
int tl_lock_uart_encode(unsigned command, const unsigned char *payload, size_t length,
                        unsigned char *out, size_t capacity)
{
    size_t i;
    unsigned sum = 0;
    if (!out || !command || command > 255 || length > 280 ||
        (length && !payload) || capacity < length + 7) return TL_LOCK_INVALID;
    /* 允许负载与输出重叠，先复制再写头。 */
    if (length) memmove(out + 6, payload, length);
    out[0] = 0x55; out[1] = 0xAA; out[2] = 2; out[3] = (unsigned char)command;
    out[4] = (unsigned char)length; out[5] = (unsigned char)(length >> 8);
    for (i = 0; i < length + 6; ++i) sum += out[i];
    out[length + 6] = (unsigned char)sum;
    return (int)length + 7;
}

static void record_crc(unsigned char raw[16]);

/*
 * 将心跳中的业务事件（Path 1..4/6..7 且 occurred==1）封装为 16 字节原记录：
 * - Path -> rawRecordType 查表：1->11(远程), 2->10(动态密码), 3->14(本地密码),
 *   4->12(刷卡), 6->13(密码试错), 7->15(异常开门)；Path 0/5/8 不由此函数产出记录；
 * - [0..3] utc(LE), [4..7] unlock_count(LE), [8..9] status(bit0=door, bit1..4=type, bit9=ble),
 *   [10] password_index(Path 2/3), [11..14] card(Path 4 反序小端), [15] CRC-8。
 */
int tl_lock_uart_record(const tl_uart_heartbeat *heartbeat, unsigned known, unsigned door,
                        unsigned char raw[16], unsigned *valid)
{
    /* 索引为心跳 Path(0..7)，值为原记录类型号 rawRecordType（0 表示非业务记录通道）。 */
    static const unsigned char types[] = {0, 11, 10, 14, 12, 0, 13, 15};
    unsigned i, status;
    if (!heartbeat || !raw || !valid || known > 1 || door > 1 ||
        heartbeat->ble > 1 || heartbeat->occurred > 1 || heartbeat->password_index > 255)
        return TL_LOCK_INVALID;
    *valid = 0; memset(raw, 0, 16);
    if (!heartbeat->occurred || heartbeat->path < 1 || heartbeat->path > 7 || heartbeat->path == 5) return 0;
    if (!heartbeat->utc) return TL_LOCK_TIME_UNKNOWN;
    if (!known) return TL_LOCK_INVALID;
    /* 原Record.c仅在门磁为开时把Path7登记为异常开门，不将关门视为解除。 */
    if (heartbeat->path == 7 && !door) return 0;
    write32(raw, heartbeat->utc); write32(raw + 4, heartbeat->unlock_count);
    status = (unsigned)types[heartbeat->path] << 1 | door | heartbeat->ble << 9;
    raw[8] = (unsigned char)status; raw[9] = (unsigned char)(status >> 8);
    if (heartbeat->path == 2 || heartbeat->path == 3) {
        raw[10] = (unsigned char)heartbeat->password_index; *valid = TL_LOCK_PASSWORD_VALID;
    }
    if (heartbeat->path == 4) {
        /* 原Record.c把线序卡号按大端读成uint32，再以AT32小端写入记录。 */
        for (i = 0; i < 4; ++i) raw[11 + i] = heartbeat->card[3 - i];
        *valid = TL_LOCK_CARD_VALID;
    }
    record_crc(raw); return 1;
}

/* 计算 16 字节原始记录前 15 字节的 CRC-8/MAXIM（反射多项式 0x8C，初值 0x00）并写入 raw[15]。 */
static void record_crc(unsigned char raw[16])
{
    unsigned i, bit;
    unsigned char crc = 0;
    for (i = 0; i < 15; ++i) { crc ^= raw[i]; for (bit = 0; bit < 8; ++bit) crc = (crc>>1)^((crc&1) ? 0x8C : 0); }
    raw[15] = crc;
}

/*
 * 原始保留编码包装：允许在 utc==0 或门磁未知（known==0）时仍生成 16 字节原件供隔离队列保存。
 * 实现技巧：临时将 0 替换为 1、门态未知时以 door=1 复用 tl_lock_uart_record 的校验与字段打包，
 * 成功后将原始 heartbeat->utc（含 0）回填到 raw[0..3] 并重算 CRC-8。
 */
int tl_lock_uart_record_pending(const tl_uart_heartbeat *heartbeat, unsigned known, unsigned door,
    unsigned char raw[16], unsigned *valid)
{
    tl_uart_heartbeat copy;
    int result;
    if (!heartbeat || known > 1 || door > 1) return TL_LOCK_INVALID;
    copy = *heartbeat;
    if (!copy.utc) copy.utc = 1;
    result = tl_lock_uart_record(&copy, 1, known ? door : 1, raw, valid);
    if (result == 1) { write32(raw, heartbeat->utc); record_crc(raw); }
    return result;
}

/* 编码本板 Path 8 / Sta 1 防拆事件原件：[0..3] utc（可为 0）、[4..7] unlock_count、[8..14] 全 0、[15] CRC-8。 */
int tl_lock_uart_tamper(const tl_uart_heartbeat *h, unsigned char raw[16])
{
    if(!h || !raw || h->path!=8 || h->occurred!=1) return TL_LOCK_INVALID;
    memset(raw,0,16); write32(raw,h->utc); write32(raw+4,h->unlock_count);
    record_crc(raw); return 1;
}

/* 编码 16 字节状态快照记录（类型码 0）：携带可信 utc、开锁次数、door（raw[8] bit0）与 ble（raw[9] bit1）。 */
int tl_lock_uart_snapshot(uint32_t utc, uint32_t count, unsigned ble, unsigned door, unsigned char raw[16])
{
    if (!raw || !utc || ble > 1 || door > 1) return TL_LOCK_INVALID;
    memset(raw, 0, 16); write32(raw, utc); write32(raw+4, count);
    raw[8] = (unsigned char)door; raw[9] = (unsigned char)(ble<<1); record_crc(raw); return 1;
}

/*
 * 组装并编码 16 字节网口->锁控心跳（命令 0x01，总帧长 23 字节）：
 * - 校验 MAC 为非全 0、非全 FF 的单播地址，且门磁必须已可信（known==1）；
 * - payload[0] = online | (door << 1)；payload[1..2] 按原 main.c MAC 异或规则生成身份字节；
 * - payload[3..8] MAC、payload[9..12] IP、payload[13..14] 小端端口、payload[15] 网络线版本号。
 */
int tl_lock_uart_network_heartbeat(const unsigned char mac[6], const unsigned char ip[4],
                                   uint16_t port, unsigned version, unsigned online,
                                   unsigned known, unsigned door, unsigned char *out, size_t capacity)
{
    unsigned char payload[16];
    unsigned i, any = 0, all = 255;
    if (!mac || !ip || version > 255 || online > 1 || known != 1 || door > 1) return TL_LOCK_INVALID;
    /* 拒绝全 0、广播全 FF 及多播（首字节最低位为 1）MAC 地址。 */
    for (i = 0; i < 6; ++i) { any |= mac[i]; all &= mac[i]; }
    if (!any || all == 255 || (mac[0] & 1)) return TL_LOCK_INVALID;
    memset(payload, 0, sizeof(payload)); payload[0] = (unsigned char)(online | door << 1);
    payload[1] = (mac[0] ^ mac[1] ^ mac[2]) & 15;
    payload[2] = mac[3] ^ mac[4] ^ mac[5]; memcpy(payload + 3, mac, 6);
    memcpy(payload + 9, ip, 4);
    payload[13] = (unsigned char)port; payload[14] = (unsigned char)(port >> 8);
    payload[15] = (unsigned char)version;
    return tl_lock_uart_encode(1, payload, sizeof(payload), out, capacity);
}
