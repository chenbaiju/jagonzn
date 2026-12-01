package main

import "golang.org/x/sys/unix"

func monotonicSeconds() (float64, error) {
	var t unix.Timespec
	err := unix.ClockGettime(unix.CLOCK_MONOTONIC, &t)
	return float64(t.Sec) + float64(t.Nsec)/1e9, err
}
