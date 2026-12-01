// 使用冻结的官方NTS实现验证TLS身份、回包认证及请求关联；不修改系统时钟。
package main

import (
	"context"
	"crypto/rand"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"github.com/facebook/time/ntp/ntske"
	"github.com/facebook/time/ntp/protocol"
	"github.com/facebook/time/ntp/protocol/nts"
	"math"
	"net"
	"os"
	"sort"
	"strconv"
	"time"
)

func sample(host string, index int) (map[string]any, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 2500*time.Millisecond)
	defer cancel()
	conf, err := ntske.ClientTLSConfig("")
	if err != nil {
		return nil, err
	}
	client := ntske.Client{Timeout: 1500 * time.Millisecond, SupportedAEAD: []uint16{15}}
	result, err := client.Handshake(ctx, net.JoinHostPort(host, "4460"), conf)
	if err != nil {
		return nil, err
	}
	remote := result.NTPServer
	if remote == "" {
		remote = host
	}
	port := result.NTPPort
	if port == 0 {
		port = 123
	}
	addresses, err := net.DefaultResolver.LookupNetIP(ctx, "ip4", remote)
	if err != nil {
		return nil, err
	}
	sort.Slice(addresses, func(i, j int) bool { return addresses[i].String() < addresses[j].String() })
	if index < 0 || index >= len(addresses) {
		return nil, errors.New("NTS peer address index unavailable")
	}
	conn, err := (&net.Dialer{}).DialContext(ctx, "udp4", net.JoinHostPort(addresses[index].String(), strconv.Itoa(int(port))))
	if err != nil {
		return nil, err
	}
	defer conn.Close()
	if len(result.Cookies) == 0 {
		return nil, errors.New("no NTS cookie")
	}
	uid := make([]byte, 32)
	if _, err = rand.Read(uid); err != nil {
		return nil, err
	}
	t1 := time.Now()
	sec, frac := protocol.Time(t1)
	wire, err := nts.BuildNTSRequest(protocol.Packet{Settings: 0x23, TxTimeSec: sec, TxTimeFrac: frac}, nts.RequestParams{AEAD: protocol.AEADAlgorithm(result.AEAD), C2S: result.C2S, Cookie: result.Cookies[0], UniqueID: uid})
	if err != nil {
		return nil, err
	}
	if err = conn.SetDeadline(time.Now().Add(650 * time.Millisecond)); err != nil {
		return nil, err
	}
	if _, err = conn.Write(wire); err != nil {
		return nil, err
	}
	buffer := make([]byte, 1500)
	n, err := conn.Read(buffer)
	t4 := time.Now()
	if err != nil {
		return nil, err
	}
	packet, _, err := nts.VerifyNTSResponse(buffer[:n], protocol.AEADAlgorithm(result.AEAD), result.S2C, uid)
	if err != nil {
		return nil, err
	}
	utc, bound, err := measurement(packet, t1, t4, sec, frac)
	if err != nil {
		return nil, err
	}
	a, err := monotonicSeconds()
	if err != nil {
		return nil, err
	}
	at := time.Now()
	b, err := monotonicSeconds()
	if err != nil {
		return nil, err
	}
	if b < a || b-a > .001 {
		return nil, errors.New("clock anchor preemption")
	}
	bound += (b-a)*500 + .001
	return map[string]any{"verified": true, "source": host, "peer": conn.RemoteAddr().String(), "ntp_server": remote, "utc_ms": float64(utc.Add(at.Sub(t4)).UnixNano()) / 1e6, "anchor_mono_seconds": (a + b) / 2, "bound_ms": bound, "rtt_ms": float64(t4.Sub(t1)) / float64(time.Millisecond), "root_delay_ms": float64(packet.RootDelay) / 65536 * 1000, "root_dispersion_ms": float64(packet.RootDispersion) / 65536 * 1000}, nil
}

func measurement(p *protocol.Packet, t1, t4 time.Time, sec, frac uint32) (time.Time, float64, error) {
	if p.Settings>>6 != 0 || p.Settings&7 != 4 || (p.Settings>>3)&7 != 4 || p.Stratum < 1 || p.Stratum > 15 || p.OrigTimeSec != sec || p.OrigTimeFrac != frac {
		return time.Time{}, 0, errors.New("invalid NTP status or origin")
	}
	t2 := protocol.Unix(p.RxTimeSec, p.RxTimeFrac)
	t3 := protocol.Unix(p.TxTimeSec, p.TxTimeFrac)
	elapsed := t4.Sub(t1)
	processing := t3.Sub(t2)
	if elapsed < 0 || processing < 0 || processing > elapsed || t2.Unix() < 1704067200 || t3.Unix() > 4102444799 || int32(p.RootDelay) < 0 {
		return time.Time{}, 0, errors.New("invalid NTP interval")
	}
	// 检测墙钟变化：持续时间用单调时钟，UTC差值只用于此对照。
	if math.Abs(float64(t4.UnixNano()-t1.UnixNano()-int64(elapsed))) > float64(time.Millisecond) {
		return time.Time{}, 0, errors.New("wall clock step")
	}
	offset := protocol.Offset(t1, t2, t3, t4)
	bound := float64(elapsed-processing)/2e6 + float64(p.RootDelay)/65536*500 + float64(p.RootDispersion)/65536*1000 + math.Ldexp(1000, int(p.Precision)) + 2
	return t4.Add(time.Duration(offset)), bound, nil
}

func main() {
	host := flag.String("server", "time.cloudflare.com", "已审查NTS服务器")
	index := flag.Int("address-index", 0, "认证服务器的DNS IPv4地址序号")
	flag.Parse()
	switch *host {
	case "time.cloudflare.com", "nts.meta.com", "nts.netnod.se", "1.ntp.ubuntu.com":
	default:
		fmt.Fprintln(os.Stderr, "unreviewed source")
		os.Exit(2)
	}
	result, err := sample(*host, *index)
	if err != nil {
		json.NewEncoder(os.Stdout).Encode(map[string]any{"verified": false, "error": err.Error()})
		os.Exit(1)
	}
	json.NewEncoder(os.Stdout).Encode(result)
}
