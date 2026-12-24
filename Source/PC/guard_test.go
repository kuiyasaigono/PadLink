package main

import (
	"errors"
	"net"
	"net/http/httptest"
	"testing"
	"time"
)

type badSocket struct{ reads int }

func (s *badSocket) ReadFromUDP([]byte) (int, *net.UDPAddr, error) {
	s.reads++
	if s.reads > 1 {
		panic("looping retry")
	}
	return 0, nil, errors.New("mock read error")
}
func TestReadError(t *testing.T) {
	s := &badSocket{}
	if receive(s) == nil || s.reads != 1 {
		t.Fatal("read error not handled")
	}
}
func TestBudget(t *testing.T) {
	now := time.Now()
	g := guard{start: now, wall: now}
	for i := 1; i <= 3; i++ {
		tick := now.Add(time.Duration(i) * time.Second)
		if err := g.check(tick, tick, time.Duration(i)*500*time.Millisecond); (err != nil) != (i == 3) {
			t.Fatal(i)
		}
	}
	g = guard{start: now, wall: now}
	if g.check(now.Add(59*time.Second), time.Time{}, 0) != nil || g.check(now.Add(60*time.Second), time.Time{}, 0) == nil {
		t.Fatal("idle")
	}
	b := burst{}
	for i := 1; i <= 1801; i++ {
		if b.allow(now) != (i <= 1800) {
			t.Fatal(i)
		}
	}
	if !b.allow(now.Add(time.Second)) {
		t.Fatal("window")
	}
}
func TestFrame(t *testing.T) {
	latest = frame{data: []byte{1, 2}, when: time.Now()}
	state.Frames = 123
	for path, want := range map[string]int{"/frame?after=123": 304, "/frame?after=122": 200, "/shot": 200} {
		r := httptest.NewRequest("GET", "http://127.0.0.1:32146"+path, nil)
		w := httptest.NewRecorder()
		serve(w, r)
		if w.Code != want {
			t.Fatal(path, w.Code)
		}
	}
}
