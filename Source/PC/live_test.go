package main

import (
	"bytes"
	"context"
	"encoding/binary"
	"image"
	"image/jpeg"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"testing"
	"time"
)

func TestLiveGuards(t *testing.T) {
	resetVideoTests(t)
	r := httptest.NewRequest("GET", "http://"+localHost+"/live.mkv", nil)
	for i := 0; i < maxVideoClients; i++ {
		videoClients[make(chan struct{}, 1)] = struct{}{}
	}
	w := httptest.NewRecorder()
	liveStream(w, r)
	if w.Code != 429 || len(listeners) != 0 {
		t.Fatal("video limit")
	}
	clear(videoClients)
	for i := 0; i < 2; i++ {
		listeners[make(chan packet, 1)] = true
	}
	defer clear(listeners)
	w = httptest.NewRecorder()
	liveStream(w, r)
	if w.Code != 429 || len(videoClients) != 0 {
		t.Fatal("audio limit")
	}
}

func TestLiveClock(t *testing.T) {
	var c mkvClock
	block := make([]byte, 1152)
	var last int64
	for n := int64(0); n < 200; n++ {
		at := n*6 + (n%3)*2
		pts, pcm := c.audio(at, block)
		if pts != n*6 || len(pcm) != len(block) {
			t.Fatal("jitter", pts, n)
		}
		last = pts
	}
	if pts, _ := c.audio(6000, block); pts != 6000 || pts <= last {
		t.Fatal("stall")
	}
	for range 100 {
		c.audio(6000, block)
	}
	if c.samples/48 > 6048 {
		t.Fatal("audio drift")
	}
}

func TestLiveEvents(t *testing.T) {
	resetVideoTests(t)
	r := httptest.NewRequest("GET", "http://"+localHost+"/live.mkv", nil)
	ctx, cancel := context.WithTimeout(r.Context(), time.Second)
	defer cancel()
	jpg := testFramePacket(t, 1)[12:]
	w := &videoRecorder{ResponseRecorder: httptest.NewRecorder()}
	n := 0
	w.after = func() {
		n++
		mu.Lock()
		defer mu.Unlock()
		switch n {
		case 1:
			latest = frame{jpg, time.Now()}
			state.Frames++
			notifyVideoLocked()
		case 2:
			clearVideoLocked()
		default:
			cancel()
		}
	}
	liveStream(w, r.WithContext(ctx))
	b := w.Body.Bytes()
	if n != 3 || w.Code != 200 || bytes.Count(b, jpg) != 1 || bytes.Count(b, mkvBlank()) != 2 || len(listeners) != 0 || len(videoClients) != 0 {
		t.Fatal("clear or cleanup", n)
	}
	if i := bytes.Index(b, jpg); !bytes.Contains(b[i:], mkvBlank()) {
		t.Fatal("old title visible")
	}
}

// Optional standard FFmpeg validation. Only silence and test images are
// piped through the decoder. No disk media, playback or network required.
func TestLiveFFmpeg(t *testing.T) {
	if os.Getenv("PADLINK_TEST_LIVE") != "1" {
		t.Skip("PADLINK_TEST_LIVE=1 enables the optional FFmpeg test")
	}
	path, err := exec.LookPath("ffmpeg")
	if err != nil {
		t.Skip("optional FFmpeg test")
	}
	w := httptest.NewRecorder()
	w.Write(mkvHeader(854, 480))
	var b bytes.Buffer
	img := image.NewYCbCr(image.Rect(0, 0, 854, 480), image.YCbCrSubsampleRatio422)
	for i := range img.Y {
		img.Y[i] = byte(i % 193)
	}
	if err := jpeg.Encode(&b, img, nil); err != nil {
		t.Fatal(err)
	}
	pcm := make([]byte, 48*4*10)
	for i := int64(0); i < 100; i++ {
		ms := i * 10
		if i*30/100 != (i+1)*30/100 {
			jpg := b.Bytes()
			if i >= 50 && i < 70 {
				jpg = mkvBlank()
			}
			if err := mkvBlock(w, 1, ms, ms, jpg); err != nil {
				t.Fatal(err)
			}
		}
		if err := mkvBlock(w, 2, ms, ms, pcm); err != nil {
			t.Fatal(err)
		}
	}
	for _, p := range [][]byte{[]byte("A_PCM/INT/LIT"), []byte("V_MJPEG"), binary.BigEndian.AppendUint32(nil, 0x1f43b675)} {
		if !bytes.Contains(w.Body.Bytes(), p) {
			t.Fatal("missing field")
		}
	}
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, path, "-hide_banner", "-loglevel", "error", "-xerror", "-i", "pipe:0", "-map", "0:v:0", "-map", "0:a:0", "-f", "null", "-")
	cmd.Stdin = w.Body
	if out, err := cmd.CombinedOutput(); err != nil || len(out) > 0 {
		t.Fatalf("%v %s", err, out)
	}
}

// Exercise an HTTP connection on an ephemeral loopback port, including
// startup without input, an active session and a game change.
func TestLiveHTTP(t *testing.T) {
	if os.Getenv("PADLINK_TEST_LIVE") != "1" {
		t.Skip("PADLINK_TEST_LIVE=1 enables the optional FFmpeg test")
	}
	path, err := exec.LookPath("ffmpeg")
	if err != nil {
		t.Skip("optional FFmpeg test")
	}
	resetVideoTests(t)
	var buf bytes.Buffer
	img := image.NewYCbCr(image.Rect(0, 0, 854, 480), image.YCbCrSubsampleRatio420)
	for i := range img.Y {
		img.Y[i] = byte(i % 251)
	}
	if err := jpeg.Encode(&buf, img, nil); err != nil {
		t.Fatal(err)
	}
	jpg := buf.Bytes()
	s := httptest.NewServer(http.HandlerFunc(liveStream))
	defer s.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, path, "-hide_banner", "-loglevel", "info", "-xerror", "-i", s.URL+"/live.mkv", "-map", "0:v:0", "-map", "0:a:0", "-t", "1.5", "-enc_time_base:v", "1:1000", "-f", "null", "-")
	var out bytes.Buffer
	cmd.Stderr = &out
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	ready := make(chan error, 1)
	go func() { ready <- cmd.Wait() }()
	tick := time.NewTicker(6 * time.Millisecond)
	defer tick.Stop()
	seq := uint32(0)
	silence := make([]byte, 1152)
	for {
		select {
		case err := <-ready:
			t.Log(out.String())
			if err != nil || !bytes.Contains(out.Bytes(), []byte("Video: mjpeg")) || !bytes.Contains(out.Bytes(), []byte("Audio: pcm_s16le, 48000 Hz, stereo")) || bytes.Contains(out.Bytes(), []byte("non monotonically")) {
				t.Fatal(err)
			}
			return
		case now := <-tick.C:
			mu.Lock()
			if len(videoClients) > 0 {
				seq++
				if seq == 120 {
					clearVideoLocked()
				}
				if seq >= 18 && (seq < 120 || seq >= 150) {
					if seq%5 == 0 {
						latest = frame{jpg, now}
						state.Frames++
						notifyVideoLocked()
					}
					for ch := range listeners {
						offerAudio(ch, packet{seq: seq, rate: 48000, received: now, pcm: silence, epoch: clearSerial})
					}
				}
			}
			mu.Unlock()
		}
	}
}
