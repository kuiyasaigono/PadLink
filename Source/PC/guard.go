package main

import (
	"errors"
	"fmt"
	"net"
	"sync/atomic"
	"time"
)

type inputSocket interface {
	ReadFromUDP([]byte) (int, *net.UDPAddr, error)
}
type burst struct {
	start time.Time
	count int
}

func (b *burst) allow(t time.Time) bool {
	if b.start.IsZero() || t.Sub(b.start) >= time.Second {
		b.start = t
		b.count = 0
	}
	b.count++
	return b.count <= 1800
}

type guard struct {
	start, wall time.Time
	cpu         time.Duration
	high        int
}

func (g *guard) check(now, last time.Time, cpu time.Duration) error {
	if last.IsZero() {
		if now.Sub(g.start) >= 60*time.Second {
			return errors.New("no initial video or audio for 60 seconds")
		}
	} else if now.Sub(last) >= 180*time.Second {
		return errors.New("no video or audio for 180 seconds")
	}
	if cpu-g.cpu > (now.Sub(g.wall) * 4 / 10) {
		g.high++
	} else {
		g.high = 0
	}
	g.cpu = cpu
	g.wall = now
	if g.high >= 3 {
		return errors.New("receiver CPU budget exceeded")
	}
	return nil
}

var httpCount atomic.Int32

func monitor() error {
	now := time.Now()
	cpu, err := processCPU()
	if err != nil {
		return err
	}
	g := guard{start: now, wall: now, cpu: cpu}
	timer := time.NewTicker(time.Second)
	defer timer.Stop()
	for t := range timer.C {
		cpu, err = processCPU()
		if err != nil {
			return err
		}
		if httpCount.Swap(0) > 120 {
			return fmt.Errorf("too many preview requests")
		}
		mu.Lock()
		last := lastMedia
		mu.Unlock()
		if err = g.check(t, last, cpu); err != nil {
			return err
		}
	}
	return nil
}
