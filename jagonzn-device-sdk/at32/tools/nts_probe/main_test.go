package main

import (
	"github.com/facebook/time/ntp/protocol"
	"testing"
	"time"
)

func TestAuthenticatedMeasurementInterval(t *testing.T) {
	t1 := time.Date(2026, 10, 23, 8, 0, 0, 0, time.UTC)
	t4 := t1.Add(150 * time.Millisecond)
	s, f := protocol.Time(t1)
	rxs, rxf := protocol.Time(t1.Add(60 * time.Millisecond))
	txs, txf := protocol.Time(t1.Add(61 * time.Millisecond))
	p := protocol.Packet{Settings: 0x24, Stratum: 1, Precision: -24, OrigTimeSec: s, OrigTimeFrac: f, RxTimeSec: rxs, RxTimeFrac: rxf, TxTimeSec: txs, TxTimeFrac: txf}
	utc, bound, err := measurement(&p, t1, t4, s, f)
	if err != nil || bound < 76 || bound > 77 || utc.Before(t1) || utc.After(t4) {
		t.Fatalf("invalid measurement: %v %v %v", utc, bound, err)
	}
	for _, change := range []func(*protocol.Packet){func(p *protocol.Packet) { p.Settings |= 0xc0 }, func(p *protocol.Packet) { p.Settings = 0x23 }, func(p *protocol.Packet) { p.Stratum = 0 }, func(p *protocol.Packet) { p.OrigTimeFrac++ }, func(p *protocol.Packet) { p.RootDelay = 0xffffffff }, func(p *protocol.Packet) { p.RxTimeSec = p.TxTimeSec + 1 }} {
		bad := p
		change(&bad)
		if _, _, err := measurement(&bad, t1, t4, s, f); err == nil {
			t.Fatal("accepted invalid authenticated NTP header")
		}
	}
}
