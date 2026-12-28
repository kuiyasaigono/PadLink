package main

import (
	"bytes"
	"context"
	"encoding/binary"
	"encoding/json"
	"image"
	"image/jpeg"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

func resetVideoTests(t *testing.T) {
	t.Helper()
	if len(videoClients) != 0 {
		t.Fatal("leftover client")
	}
	prev := httpCount.Swap(0)
	oldFrame, oldState, oldSerial, oldCounter := latest, state, clearSerial, completed
	oldTest, oldChunk, oldAudio, oldSignal, oldMedia := lastTest, lastChunk, lastAudio, lastSignal, lastMedia
	clearVideoLocked()
	state = report{}
	t.Cleanup(func() {
		latest, state, clearSerial, completed = oldFrame, oldState, oldSerial, oldCounter
		lastTest, lastChunk, lastAudio, lastSignal, lastMedia = oldTest, oldChunk, oldAudio, oldSignal, oldMedia
		httpCount.Store(prev)
		clear(videoClients)
	})
}

func TestVideoTiming(t *testing.T) {
	t0 := time.Now()
	var c videoCursor
	f := frame{[]byte("first"), t0}
	if data, wait := c.next(t0, f, 10, 1); wait != 0 || string(data) != "first" {
		t.Fatal("first JPEG")
	}
	if _, wait := c.next(t0, f, 10, 1); wait != 2*time.Second {
		t.Fatal("repeated frame")
	}
	f = frame{[]byte("drop"), t0.Add(time.Millisecond)}
	if _, wait := c.next(f.when, f, 11, 1); wait != videoInterval-videoSlack-time.Millisecond {
		t.Fatal("rate limit")
	}
	f = frame{[]byte("latest"), t0.Add(videoInterval)}
	if data, wait := c.next(f.when, f, 12, 1); wait != 0 || string(data) != "latest" {
		t.Fatal("latest only")
	}
	if _, wait := c.next(f.when.Add(1500*time.Millisecond), f, 12, 1); wait != 500*time.Millisecond {
		t.Fatal("early clear")
	}
	clearAt := f.when.Add(2 * time.Second)
	if data, wait := c.next(clearAt, f, 12, 1); wait != 0 || len(data) > 0 {
		t.Fatal("stale frame")
	}
	if _, wait := c.next(clearAt, f, 12, 1); wait != time.Second {
		t.Fatal("keepalive pacing")
	}
	if data, wait := c.next(clearAt.Add(time.Second), f, 12, 1); wait != 0 || len(data) > 0 {
		t.Fatal("keepalive marker")
	}
	// Simulate consecutive 30fps delivery, then SWITCH and a new JPEG
	// arriving while the viewer was inside an earlier write.
	for i := uint64(1); i <= 120; i++ {
		f.when = clearAt.Add(2*time.Second + time.Duration(i)*time.Second/30)
		if data, wait := c.next(f.when, f, 12+i, 1); wait != 0 || len(data) == 0 {
			t.Fatal("dropped 30 fps frame", i)
		}
	}
	f.when = f.when.Add(40 * time.Millisecond)
	if data, wait := c.next(f.when, f, 133, 2); wait != 0 || len(data) > 0 {
		t.Fatal("transition clear")
	}
	if data, wait := c.next(f.when, f, 133, 2); wait != 0 || len(data) == 0 {
		t.Fatal("first frame after transition")
	}
}

func TestRollingFPS(t *testing.T) {
	resetVideoTests(t)
	now := time.Now()
	for i := 0; i < 4050; i++ {
		completed.record(now.Add(-time.Duration(4050-i) * time.Second / 30))
	}
	if got := completed.fps(now); got != 29 {
		t.Fatal("1 second boundary", got)
	}
	completed.record(now)
	if got := completed.fps(now); got != 30 {
		t.Fatal("rolling count", got)
	}
	if completed.fps(now.Add(time.Second)) != 0 {
		t.Fatal("stale FPS")
	}
	r := httptest.NewRequest("GET", "http://"+localHost+"/status", nil)
	w := httptest.NewRecorder()
	serve(w, r)
	var payload map[string]any
	if json.Unmarshal(w.Body.Bytes(), &payload) != nil {
		t.Fatal("status JSON")
	}
	if fps, ok := payload["FPS"].(float64); !ok || fps == 0 || fps > 30 {
		t.Fatal("status FPS", fps)
	}
	clearVideoLocked()
	if completed.fps(now) != 0 {
		t.Fatal("frame counter survived switch")
	}
}

func testFramePacket(t *testing.T, seq uint32) []byte {
	var data bytes.Buffer
	if err := jpeg.Encode(&data, image.NewGray(image.Rect(0, 0, 8, 8)), nil); err != nil {
		t.Fatal(err)
	}
	h := make([]byte, 12)
	copy(h, "PAD1")
	binary.BigEndian.PutUint32(h[4:], seq)
	h[11] = 1
	return append(h, data.Bytes()...)
}

func TestVideoEvents(t *testing.T) {
	resetVideoTests(t)
	for _, event := range []string{"STOP", "06 SWITCH", "07 SWITCH", "08 SWITCH"} {
		input := &fakeMedia{frames: [][]byte{testFramePacket(t, 40), []byte("PLT1" + event)}}
		if receive(input) != io.EOF || len(latest.data) != 0 || completed.size != 0 || lastMedia.IsZero() {
			t.Fatal("clear on", event)
		}
	}
	n := state.Frames
	input := &fakeMedia{frames: [][]byte{testFramePacket(t, 40), []byte("PLT107 START"), testFramePacket(t, 1), testFramePacket(t, 1)}}
	if receive(input) != io.EOF || state.Frames != n+2 || completed.size != 1 || len(latest.data) == 0 {
		t.Fatal("07 session restart and duplicate suppression")
	}
}

// Use a ResponseRecorder only. No live server, network or decoder is needed.
type videoRecorder struct {
	*httptest.ResponseRecorder
	after func()
}

func (w *videoRecorder) Flush() { w.ResponseRecorder.Flush(); w.after() }

func TestVideoRecords(t *testing.T) {
	resetVideoTests(t)
	r := httptest.NewRequest(http.MethodGet, "http://"+localHost+"/video", nil)
	ctx, cancel := context.WithTimeout(r.Context(), time.Second)
	defer cancel()
	jpg := testFramePacket(t, 1)[12:]
	w := &videoRecorder{ResponseRecorder: httptest.NewRecorder()}
	count := 0
	w.after = func() {
		count++
		mu.Lock()
		defer mu.Unlock()
		switch count {
		case 1: // Idle marker. Coalesce 100 incoming frame events to one.
			for i := 0; i < 100; i++ {
				state.Frames++
				latest = frame{[]byte("older"), time.Now()}
				if i == 99 {
					latest.data = jpg
				}
				notifyVideoLocked()
			}
			for ch := range videoClients {
				if len(ch) != 1 || cap(ch) != 1 {
					t.Fatal("video backlog")
				}
			}
		case 2:
			clearVideoLocked()
		default:
			cancel()
		}
	}
	serve(w, r.WithContext(ctx))
	if count != 3 || w.Code != 200 || w.Header().Get("Content-Type") != "application/octet-stream" || len(videoClients) != 0 {
		t.Fatal("stream lifecycle", count, w.Code, len(videoClients))
	}
	var expected bytes.Buffer
	for _, p := range [][]byte{nil, jpg, nil} {
		binary.Write(&expected, binary.LittleEndian, uint32(len(p)))
		expected.Write(p)
	}
	if !bytes.Equal(expected.Bytes(), w.Body.Bytes()) {
		t.Fatal("stream framing")
	}
}

func TestVideoGuards(t *testing.T) {
	resetVideoTests(t)
	for i := 0; i < maxVideoClients; i++ {
		videoClients[make(chan struct{}, 1)] = struct{}{}
	}
	for _, x := range []struct {
		host, method string
		code         int
	}{
		{localHost, "GET", 429}, {"outside.invalid", "GET", 403}, {localHost, "POST", 403},
	} {
		r := httptest.NewRequest(x.method, "http://"+x.host+"/video", nil)
		w := httptest.NewRecorder()
		serve(w, r)
		if w.Code != x.code {
			t.Fatal(x, w.Code)
		}
	}
}

func TestLiteFPS(t *testing.T) {
	c := videoCursor{lite: true}
	start := time.Now()
	count := 0
	for i := 0; i < 300; i++ {
		t0 := start.Add(time.Duration(i) * time.Second / 30)
		data, _ := c.next(t0, frame{[]byte{1}, t0}, uint64(i+1), 0)
		if data != nil {
			count++
		}
	}
	if count != 150 {
		t.Fatal("lite count", count)
	}
	if data, wait := c.next(start.Add(10*time.Second), frame{}, 300, 1); len(data) != 0 || wait != 0 {
		t.Fatal("lite did not clear")
	}
}
