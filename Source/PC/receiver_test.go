package main

import (
	"bytes"
	"encoding/binary"
	"image"
	"image/jpeg"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func setupTests(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", root)
	t.Setenv("AppData", root)
	t.Setenv("HOME", root)
	path, err := configFile()
	if err != nil || !strings.HasPrefix(path, root+string(os.PathSeparator)) {
		t.Fatalf("test config path %q: %v", path, err)
	}
	adjustment = controls{active: levels{100, 100}}
	httpCount.Store(0)
	t.Cleanup(func() {
		adjustment = controls{active: levels{100, 100}}
		httpCount.Store(0)
	})
	return path
}

func settingsRequest(t *testing.T, method, body string, want int, expect string, modify ...func(*http.Request)) {
	t.Helper()
	r := httptest.NewRequest(method, "http://"+localHost+"/settings", strings.NewReader(body))
	if method == http.MethodPost {
		r.Header.Set("Content-Type", "application/json")
		r.Header.Set("Origin", "http://"+localHost)
	}
	for _, f := range modify {
		f(r)
	}
	w := httptest.NewRecorder()
	serve(w, r)
	if w.Code != want || (want == 200 && (strings.TrimSpace(w.Body.String()) != expect || w.Header().Get("Content-Type") != "application/json")) {
		t.Fatalf("%s %q got %d %s, want %d %q", method, body, w.Code, w.Body.String(), want, expect)
	}
}

func TestSettingsPersistence(t *testing.T) {
	path := setupTests(t)
	const def = `{"volume":100,"tone":100}`
	const custom = `{"volume":400,"tone":0}`
	settingsRequest(t, "GET", "", 200, def)
	settingsRequest(t, "POST", custom, 200, custom)
	settingsRequest(t, "GET", "", 200, custom)
	if _, err := os.Stat(filepath.Dir(path)); !os.IsNotExist(err) {
		t.Fatal("unexpected settings directory")
	}
	settingsRequest(t, "POST", `{"volume":400,"tone":0,"save":true}`, 200, custom)
	if got := loadLevels(); got != (levels{400, 0}) {
		t.Fatal("persist", got)
	}
	settingsRequest(t, "POST", `{"volume":0,"tone":100,"save":false}`, 200, `{"volume":0,"tone":100}`)
	if got := loadLevels(); got != (levels{400, 0}) {
		t.Fatal("non-persistent update changed disk", got)
	}
	settingsRequest(t, "POST", `{"save":true,"tone":35,"volume":220}`, 200, `{"volume":220,"tone":35}`, func(r *http.Request) { r.Header.Set("Content-Type", "application/json; charset=utf-8") })
	if got := loadLevels(); got != (levels{220, 35}) {
		t.Fatal("replace", got)
	}
	files, err := os.ReadDir(filepath.Dir(path))
	if err != nil || len(files) != 1 || files[0].Name() != "pc04.json" {
		t.Fatal("unexpected files", files, err)
	}
	if err := os.WriteFile(path, []byte("bad"), 0600); err != nil {
		t.Fatal(err)
	}
	if got := loadLevels(); got != (levels{100, 100}) {
		t.Fatal("invalid config", got)
	}
}

func TestInvalidSettings(t *testing.T) {
	path := setupTests(t)
	const ok = `{"volume":20,"tone":30}`
	for _, s := range []string{"", `{}`, `[]`, `{"volume":1}`, `{"tone":1}`, `{"volume":0,"tone":null}`, `{"volume":-1,"tone":10}`, `{"volume":401,"tone":0}`, `{"volume":100,"tone":-1}`, `{"volume":100,"tone":101}`, `{"volume":10.5,"tone":90}`, `{"volume":"100","tone":30}`, `{"volume":10,"tone":50,"save":null}`, `{"volume":10,"tone":50,"save":0}`, `{"volume":10,"tone":0,"tone":0}`, `{"volume":10,"tone":50,"junk":true}`, ok + ok, ok + "!"} {
		settingsRequest(t, "POST", s, 400, "")
	}
	settingsRequest(t, "POST", ok, 403, "", func(r *http.Request) { r.Header.Del("Origin") })
	settingsRequest(t, "POST", ok, 403, "", func(r *http.Request) { r.Header.Set("Origin", "https://host.invalid") })
	settingsRequest(t, "POST", ok, 403, "", func(r *http.Request) { r.Host = "localhost:32146" })
	settingsRequest(t, "POST", ok, 415, "", func(r *http.Request) { r.Header.Set("Content-Type", "text/plain") })
	settingsRequest(t, "POST", strings.Repeat(" ", 257), 413, "")
	settingsRequest(t, "POST", strings.Repeat(" ", 257), 413, "", func(r *http.Request) { r.ContentLength = -1 })
	settingsRequest(t, "GET", "", 200, `{"volume":100,"tone":100}`)
	if err := os.WriteFile(filepath.Dir(path), []byte("not a directory"), 0600); err != nil {
		t.Fatal(err)
	}
	settingsRequest(t, "POST", `{"volume":40,"tone":80,"save":true}`, 500, "")
	settingsRequest(t, "GET", "", 200, `{"volume":100,"tone":100}`)
	adjustment.window = time.Now()
	adjustment.updates = 40
	settingsRequest(t, "POST", ok, 429, "")
	adjustment.updates = 0
	adjustment.saves = 4
	settingsRequest(t, "POST", `{"volume":50,"tone":50,"save":true}`, 429, "")
}

func TestMediaWatchdog(t *testing.T) {
	start := time.Now()
	g := guard{start: start, wall: start}
	at := start.Add(20 * time.Second)
	if g.check(at.Add(179*time.Second), at, 0) != nil || g.check(at.Add(180*time.Second), at, 0) == nil {
		t.Fatal("idle limit after media")
	}
}

func TestAudioSessionBounds(t *testing.T) {
	now := time.Now()
	var q pcmQueue
	put := func(seq uint32, epoch uint64) {
		q.put(packet{seq: seq, rate: 48000, epoch: epoch, pcm: make([]byte, 1152)}, now)
	}
	put(398, 1)
	put(399, 1)
	put(1, 2)
	if got := len(q.drain(nil)); got != 1152 {
		t.Fatal("session boundary", got)
	}
	for i := uint32(0); i < 10000; i++ {
		put(i, 2)
		if len(q.queue) > 33 {
			t.Fatal("queue exceeded bound")
		}
	}
	if len(q.drain(nil)) > 33*1152 {
		t.Fatal("oversized block")
	}
	put(^uint32(0), 3)
	put(0, 3)
	if got := len(q.drain(nil)); got != 2*1152 {
		t.Fatal("rollover", got)
	}
	put(2, 3)
	if len(q.drain(nil)) != 0 || len(q.drain(nil)) != 2304 {
		t.Fatal("gap handling")
	}
	q.queue[0] = packet{} // Simulate a stale map entry outside the accepted window.
	q.hold = true
	if len(q.drain(nil)) > 33*1152 || len(q.queue) != 0 {
		t.Fatal("stale packet not discarded")
	}
}

type fakeMedia struct{ frames [][]byte }

func (s *fakeMedia) ReadFromUDP(buf []byte) (int, *net.UDPAddr, error) {
	if len(s.frames) == 0 {
		return 0, nil, io.EOF
	}
	n := copy(buf, s.frames[0])
	s.frames = s.frames[1:]
	return n, &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 32401}, nil
}

func TestTitleSwitchSamePort(t *testing.T) {
	var data bytes.Buffer
	if err := jpeg.Encode(&data, image.NewGray(image.Rect(0, 0, 8, 8)), nil); err != nil {
		t.Fatal(err)
	}
	framePacket := func(seq uint32) []byte {
		h := make([]byte, 12)
		copy(h, "PAD1")
		binary.BigEndian.PutUint32(h[4:], seq)
		h[11] = 1
		return append(h, data.Bytes()...)
	}
	n := state.Frames
	s := &fakeMedia{frames: [][]byte{framePacket(120), []byte("PLT106 START"), framePacket(1), []byte("PLT105 START"), framePacket(1)}}
	if receive(s) != io.EOF || state.Frames != n+3 || lastMedia.IsZero() {
		t.Fatal("sequence reset", state.Frames)
	}
}
