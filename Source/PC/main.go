// PadLink PC receiver. Go standard library only.
package main

import (
	"bytes"
	_ "embed"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"image/jpeg"
	"io"
	"log"
	"net"
	"net/http"
	"runtime"
	"runtime/debug"
	"strings"
	"sync"
	"time"
)

//go:embed index.html
var page string

//go:embed sync.html
var syncPage string

type frame struct {
	data []byte
	when time.Time
}
type packet struct {
	seq, rate uint32
	epoch     uint64
	received  time.Time
	pcm       []byte
}
type report struct {
	IPs                                              []string
	Source, TestSource, TestText, TestTime           string
	TestAge, VideoAge, ChunkAge, AudioAge, SignalAge float64
	Width, Height, FPS                               int
	Frames, AudioPackets                             uint64
	Hz                                               uint32
}

var (
	mu                                                    sync.Mutex
	latest                                                frame
	state                                                 report
	lastTest, lastChunk, lastAudio, lastSignal, lastMedia time.Time
	listeners                                             = map[chan packet]bool{}
)

func age(t time.Time) float64 {
	if t.IsZero() {
		return -1
	}
	return time.Since(t).Seconds()
}
func diag(data []byte, src string, now time.Time) {
	if len(data) > 64 {
		data = data[:64]
	}
	text := strings.TrimSpace(strings.Map(func(r rune) rune {
		if r < 32 || r > 126 {
			return -1
		}
		return r
	}, string(data)))
	mu.Lock()
	defer mu.Unlock()
	if state.TestText != text || state.TestSource != src || now.Sub(lastTest) > 5*time.Second {
		fmt.Println("LAN test:", src, text)
	}
	state.TestText = text
	state.TestSource = src
	state.TestTime = now.Format("15:04:05")
	lastTest = now
}
func pushAudio(pkt packet, now time.Time, ip string) {
	signal := false
	for i := 0; i < len(pkt.pcm); i += 2 {
		s := int16(binary.LittleEndian.Uint16(pkt.pcm[i:]))
		if s > 8 || s < -8 {
			signal = true
			break
		}
	}
	mu.Lock()
	defer mu.Unlock()
	if now.Sub(lastAudio) > time.Second {
		fmt.Println("Audio:", ip, pkt.rate, "Hz")
	}
	lastAudio = now
	lastMedia = now
	if signal {
		lastSignal = now
	}
	state.Hz = pkt.rate
	state.AudioPackets++
	pkt.received = now
	for ch := range listeners {
		offerAudio(ch, pkt)
	}
}
func receive(c inputSocket) error {
	var rateLimit burst
	p := make([]byte, 1500)
	var pending fragments
	var source, videoPort string
	var last, lastFrame time.Time
	var id uint32
	var epoch uint64
	b := binary.BigEndian
	for {
		n, addr, e := c.ReadFromUDP(p)
		if e != nil {
			return e
		}
		if !rateLimit.allow(time.Now()) {
			return fmt.Errorf("UDP rate limit")
		}
		if n < 4 || n > 1212 || !(addr.IP.IsPrivate() || addr.IP.IsLoopback()) {
			continue
		}
		now := time.Now()
		ip := addr.IP.String()
		magic := string(p[:4])
		if magic == "PLT1" {
			diag(p[4:n], ip, now)
			message := string(p[4:n])
			boundary := message == "05 START" || message == "06 START" || message == "07 START" || message == "08 START" || message == "STOP" || message == "06 SWITCH" || message == "07 SWITCH" || message == "08 SWITCH"
			if (ip == source || source == "") && boundary {
				pending = fragments{}
				videoPort = ""
				id = 0
				lastFrame = time.Time{}

				mu.Lock()
				clearVideoLocked()
				epoch = clearSerial
				lastAudio = time.Time{}
				lastSignal = time.Time{}
				lastChunk = time.Time{}
				mu.Unlock()
			}
			continue
		}
		if n <= 12 {
			continue
		}
		seq := b.Uint32(p[4:])
		rate := b.Uint32(p[8:])
		i, k := int(b.Uint16(p[8:])), int(b.Uint16(p[10:]))
		switch magic {
		case "AUD1":
			if (rate != 32000 && rate != 48000) || n > 1164 || n%4 != 0 {
				continue
			}
		case "PAD1":
			if k > maxFragments || i >= k || (i < k-1 && n != 1212) {
				continue
			}
		default:
			continue
		}
		if ip != source {
			if now.Sub(last) < time.Second {
				continue
			}
			source = ip

			videoPort = ""
			mu.Lock()
			state.Source = source
			clearVideoLocked()
			epoch = clearSerial
			lastSignal = time.Time{}
			lastAudio = lastSignal
			lastChunk = lastSignal
			mu.Unlock()
		}
		last = now
		if magic == "AUD1" {
			pushAudio(packet{seq: seq, rate: rate, epoch: epoch, pcm: append([]byte(nil), p[12:n]...)}, now, ip)
			continue
		}
		mu.Lock()
		lastChunk = now
		mu.Unlock()
		if videoPort != addr.String() || now.Sub(lastFrame) > time.Second {
			pending = fragments{}
			videoPort = addr.String()
			id = seq - 1
			lastFrame = now
			fmt.Println("Video packets:", videoPort)
		}
		if int32(seq-id) <= 0 {
			continue
		}
		data := pending.add(seq, i, k, p[12:n], now)
		if data == nil {
			continue
		}
		cfg, err := jpeg.DecodeConfig(bytes.NewReader(data))
		if err != nil || cfg.Width < 1 || cfg.Height < 1 || cfg.Width > 864 || cfg.Height > 480 || !bytes.HasSuffix(data, []byte{255, 217}) {
			continue
		}
		lastFrame = now
		id = seq
		mu.Lock()
		if now.Sub(latest.when) > time.Second {
			fmt.Println("Video:", ip, cfg.Width, cfg.Height)
		}
		latest = frame{data, now}
		lastMedia = now
		state.Frames++
		completed.record(now)
		notifyVideoLocked()
		state.Width = cfg.Width
		state.Height = cfg.Height
		mu.Unlock()
	}
}

// Chunked PCM for each independent browser. A 4-byte little-endian length
// and 4-byte sample rate precede each group of stereo signed-16 samples.
// Keep only a short queue. Fill small gaps with silence, skip stale bursts.
func audioStream(w http.ResponseWriter, r *http.Request) {
	ch := make(chan packet, audioBacklog)
	mu.Lock()
	if len(listeners) >= 2 {
		mu.Unlock()
		http.Error(w, "too many listeners", 429)
		return
	}
	listeners[ch] = true
	mu.Unlock()
	defer func() { mu.Lock(); delete(listeners, ch); mu.Unlock() }()
	w.Header().Set("Content-Type", "application/octet-stream")
	w.WriteHeader(200)
	ctl := http.NewResponseController(w)
	if ctl.Flush() != nil {
		return
	}
	tick := time.NewTicker(audioTick)
	defer tick.Stop()
	q := pcmQueue{stable: r.URL.Query().Get("buffer") == "stable"}
	var header [8]byte
	body := make([]byte, 0, (audioHorizon+1)*maxAudioBytes)
	for {
		select {
		case <-r.Context().Done():
			return
		case p := <-ch:
			q.put(p, time.Now())
		case <-tick.C:
			if len(q.queue) == 0 {
				continue
			}
			mu.Lock()
			epoch := clearSerial
			mu.Unlock()
			body = q.drainFresh(body, time.Now(), epoch)
			if len(body) == 0 {
				continue
			}
			binary.LittleEndian.PutUint32(header[:], uint32(len(body)))
			binary.LittleEndian.PutUint32(header[4:], q.hz)
			ctl.SetWriteDeadline(time.Now().Add(2 * time.Second))
			if _, e := w.Write(header[:]); e != nil {
				return
			}
			if _, e := w.Write(body); e != nil {
				return
			}
			if ctl.Flush() != nil {
				return
			}
			ctl.SetWriteDeadline(time.Time{})
		}
	}
}
func serve(w http.ResponseWriter, r *http.Request) {
	if r.Host != localHost || (r.Method != http.MethodGet && !(r.URL.Path == "/settings" && r.Method == http.MethodPost)) {
		http.Error(w, "local only", 403)
		return
	}
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Cross-Origin-Resource-Policy", "same-origin")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Header().Set("X-Frame-Options", "DENY")
	if httpCount.Add(1) > 120 {
		http.Error(w, "rate limit", 429)
		return
	}
	switch r.URL.Path {
	case "/settings":
		adjustment.handle(w, r)
	case "/live.mkv":
		liveStream(w, r)
	case "/video":
		videoStream(w, r)
	case "/audio":
		audioStream(w, r)
	case "/status":
		mu.Lock()
		s := state
		s.FPS = completed.fps(time.Now())
		s.TestAge = age(lastTest)
		s.AudioAge = age(lastAudio)
		s.SignalAge = age(lastSignal)
		s.VideoAge = age(latest.when)
		s.ChunkAge = age(lastChunk)
		mu.Unlock()
		w.Header().Set("Content-Type", "application/json")
		json.NewEncoder(w).Encode(s)
	case "/frame", "/shot":
		mu.Lock()
		f := latest
		id := state.Frames
		mu.Unlock()
		if time.Since(f.when) >= videoStale {
			w.WriteHeader(204)
			return
		}
		w.Header().Set("X-Pad-Id", fmt.Sprint(id))
		if r.URL.Path == "/frame" && r.URL.Query().Get("after") == fmt.Sprint(id) {
			w.WriteHeader(304)
			return
		}
		if r.URL.Path == "/shot" {
			w.Header().Set("Content-Disposition", "attachment; filename=PadLink-"+time.Now().Format("20060102-150405")+".jpg")
		}
		w.Header().Set("Content-Type", "image/jpeg")
		w.Write(f.data)
	case "/sync":
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		io.WriteString(w, syncPage)
	case "/", "/obs":
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		io.WriteString(w, page)
	default:
		http.NotFound(w, r)
	}
}
func main() {
	runtime.GOMAXPROCS(1)
	debug.SetMemoryLimit(48 << 20)
	c, e := net.ListenUDP("udp4", &net.UDPAddr{Port: 32145})
	if e != nil {
		log.Fatal(e)
	}
	c.SetReadBuffer(2 << 20)
	adjustment.active = loadLevels()
	fmt.Println("PADLINK 0.9.1   /   PC IPv4")
	ips, _ := net.InterfaceAddrs()
	for _, a := range ips {
		if ip, _, _ := net.ParseCIDR(a.String()); ip.To4() != nil && ip.IsPrivate() {
			fmt.Println("   ", ip)
			state.IPs = append(state.IPs, ip.String())
		}
	}
	fmt.Println("Preview http://127.0.0.1:32146/   OBS http://127.0.0.1:32146/obs")
	fmt.Println("Low CPU: http://127.0.0.1:32146/obs?lite=1")
	fmt.Println("Auto-stop after 60 s before first media, 180 s idle after media. Ctrl+C to stop.")
	l, e := net.Listen("tcp4", "127.0.0.1:32146")
	if e != nil {
		log.Fatal(e)
	}
	done := make(chan error, 3)
	go func() { done <- receive(c) }()
	go func() { done <- monitor() }()
	srv := http.Server{Handler: http.HandlerFunc(serve), ReadHeaderTimeout: 3 * time.Second, ReadTimeout: 5 * time.Second, IdleTimeout: 8 * time.Second, MaxHeaderBytes: 16384}
	go func() { done <- srv.Serve(l) }()
	why := <-done
	c.Close()
	srv.Close()
	log.Print("PadLink stopped: ", why)
}
