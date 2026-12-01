package main

import (
	"fmt"
	"syscall"
	"unsafe"
)

var kernel = syscall.NewLazyDLL("kernel32.dll")
var queryCounter = kernel.NewProc("QueryPerformanceCounter")
var queryFrequency = kernel.NewProc("QueryPerformanceFrequency")

// 与Windows Python perf_counter相同的QPC基准，跨进程交接不依赖墙钟。
func monotonicSeconds() (float64, error) {
	var ticks, frequency int64
	ok, _, _ := queryFrequency.Call(uintptr(unsafe.Pointer(&frequency)))
	if ok == 0 || frequency <= 0 {
		return 0, fmt.Errorf("QPC frequency unavailable")
	}
	ok, _, _ = queryCounter.Call(uintptr(unsafe.Pointer(&ticks)))
	if ok == 0 {
		return 0, fmt.Errorf("QPC unavailable")
	}
	return float64(ticks) / float64(frequency), nil
}
