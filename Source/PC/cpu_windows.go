package main

import (
	"syscall"
	"time"
)

func processCPU() (time.Duration, error) {
	h, e := syscall.GetCurrentProcess()
	if e != nil {
		return 0, e
	}
	var created, exited, k, u syscall.Filetime
	if e = syscall.GetProcessTimes(h, &created, &exited, &k, &u); e != nil {
		return 0, e
	}
	ticks := func(t syscall.Filetime) uint64 { return uint64(t.HighDateTime)<<32 | uint64(t.LowDateTime) }
	return time.Duration(ticks(k)+ticks(u)) * 100, nil
}
