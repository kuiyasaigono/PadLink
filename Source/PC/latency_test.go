package main

import (
	"bytes"
	"encoding/binary"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

func TestJitteredThirtyFPSIsImmediate(t *testing.T) {
	var c videoCursor
	start := time.Now()
	// Short early arrivals are followed by longer intervals, averaging 30fps.
	spacing := []time.Duration{25, 25, 50, 28, 30, 42}
	now := start
	for id := uint64(1); id <= 301; id++ {
		f := frame{data: []byte{0x42}, when: now}
		data, wait := c.next(now, f, id, 1)
		if len(data) == 0 || wait != 0 {
			t.Fatalf("frame %d delayed %v", id, wait)
		}
		if id != 301 {
			now = now.Add(spacing[(id-1)%uint64(len(spacing))] * time.Millisecond)
		}
	}
	if now.Sub(start) != 10*time.Second {
		t.Fatal("test cadence")
	}
}

func TestVideoRateLimitAndIdleCredit(t *testing.T) {
	var c videoCursor
	start := time.Now()
	now := start
	for id := uint64(1); id <= 321; id++ {
		// Always offer a new frame immediately after the previous one.
		f := frame{data: []byte{1}, when: now}
		data, wait := c.next(now, f, id, 0)
		if id > 1 {
			if len(data) != 0 || wait <= 0 || wait > videoInterval {
				t.Fatalf("invalid pacing %v", wait)
			}
			now = now.Add(wait)
			data, wait = c.next(now, f, id, 0)
		}
		if len(data) == 0 || wait != 0 {
			t.Fatal("no frame when due")
		}
	}
	if now.Sub(start) != 10*time.Second-videoSlack {
		t.Fatal("debt not accounted", now.Sub(start))
	}
	now = now.Add(time.Minute)
	f := frame{data: []byte{1}, when: now}
	if _, wait := c.next(now, f, 322, 0); wait != 0 {
		t.Fatal("idle recovery")
	}
	if _, wait := c.next(now, f, 323, 0); wait != videoInterval-videoSlack {
		t.Fatal("banked idle credits")
	}
}

func TestFragmentReassembly(t *testing.T) {
	var pool fragments
	start := time.Now()
	// Exercise out-of-order pieces, duplicated offsets, sequence rollover
	// and the high bits of the fragment bitmap.
	seq := ^uint32(0)
	var expect []byte
	for i := 0; i < maxFragments; i++ {
		size := fragmentBytes
		if i == maxFragments-1 {
			size = 127
		}
		expect = append(expect, bytes.Repeat([]byte{byte(i)}, size)...)
	}
	var frame []byte
	for i := maxFragments - 1; i >= 0; i-- {
		data := expect[i*fragmentBytes : min((i+1)*fragmentBytes, len(expect))]
		frame = pool.add(seq, i, maxFragments, data, start)
		if i != 0 && frame != nil {
			t.Fatal("early completion")
		}
		if i == 127 {
			if pool.add(seq, i, maxFragments, make([]byte, fragmentBytes), start) != nil {
				t.Fatal("duplicate")
			}
			if pool.add(seq, i-1, maxFragments-1, data, start) != nil {
				t.Fatal("mismatched chunk count")
			}
		}
	}
	if !bytes.Equal(frame, expect) || cap(frame) != len(expect) {
		t.Fatal("assembled bytes differ")
	}
	if pool.add(3, 0, 1, []byte{1}, start) == nil || !bytes.Equal(frame, expect) {
		t.Fatal("published buffer reused")
	}
	for _, bad := range []struct{ i, k, n int }{{-1, 2, 1}, {2, 2, 1}, {0, 0, 1}, {0, 257, 1200}, {0, 2, 1199}, {0, 1, 1201}, {0, 1, 0}} {
		if pool.add(4, bad.i, bad.k, make([]byte, bad.n), start) != nil {
			t.Fatal("invalid fragment", bad)
		}
	}
}

func TestMissingFragmentsDoNotBlockNewVideo(t *testing.T) {
	var pool fragments
	start := time.Now()
	full := make([]byte, fragmentBytes)
	pool.add(1, 0, 2, full, start)
	if pool.add(1, 1, 2, []byte{1}, start.Add(fragmentLifetime)) != nil {
		t.Fatal("expired partial completed")
	}
	for seq := uint32(2); seq < 82; seq++ {
		pool.add(seq, 0, 128, full, start)
	}
	if pool.add(2, 1, 2, []byte{1}, start) != nil {
		t.Fatal("late packet replaced newer frame")
	}
	if got := pool.add(82, 0, 1, []byte{42}, start); !bytes.Equal(got, []byte{42}) {
		t.Fatal("newest starved")
	}
	allocated := 0
	for _, p := range pool {
		allocated += cap(p.data)
	}
	if allocated > 4*fragmentBytes*maxFragments {
		t.Fatal("unbounded partial queue")
	}
}

func TestFrameBytesAnd08Session(t *testing.T) {
	resetVideoTests(t)
	// A JPEG APP marker makes this fixture span more than one datagram.
	original := testFramePacket(t, 1)[12:]
	jpeg := append([]byte{0xff, 0xd8, 0xff, 0xe2, 0x07, 0x02}, make([]byte, 0x700)...)
	jpeg = append(jpeg, original[2:]...)
	if len(jpeg) <= fragmentBytes || len(jpeg) > 2*fragmentBytes {
		t.Fatal("test data length")
	}
	parts := [][]byte{jpeg[:fragmentBytes], jpeg[fragmentBytes:]}
	packetFor := func(i int) []byte {
		h := make([]byte, 12)
		copy(h, "PAD1")
		binary.BigEndian.PutUint32(h[4:], 1)
		binary.BigEndian.PutUint16(h[8:], uint16(i))
		binary.BigEndian.PutUint16(h[10:], 2)
		return append(h, parts[i]...)
	}
	s := &fakeMedia{frames: [][]byte{testFramePacket(t, 150), []byte("PLT108 START"), packetFor(1), packetFor(1), packetFor(0)}}
	if receive(s) != io.EOF || state.Frames != 2 || completed.size != 1 || !bytes.Equal(latest.data, jpeg) {
		t.Fatal("08 START or JPEG bytes")
	}
}

func TestAudioDropsOldestAndTrimsBlockedClient(t *testing.T) {
	if audioTick < 6*time.Millisecond || audioTick > 8*time.Millisecond {
		t.Fatal("dispatch period")
	}
	ch := make(chan packet, audioBacklog)
	for i := uint32(1); i <= 100; i++ {
		offerAudio(ch, packet{seq: i})
	}
	if len(ch) != audioBacklog {
		t.Fatal("backlog size")
	}
	for i := uint32(101 - audioBacklog); i <= 100; i++ {
		if p := <-ch; p.seq != i {
			t.Fatal("old packet retained", p.seq)
		}
	}
	var q pcmQueue
	now := time.Now()
	p := func(n uint32, at time.Time) packet {
		return packet{seq: n, epoch: 7, rate: 48000, pcm: make([]byte, 4), received: at}
	}
	q.put(p(1, now.Add(-time.Second)), now)
	if len(q.queue) != 0 {
		t.Fatal("expired listener data")
	}
	q.put(p(2, now), now)
	later := now.Add(30 * time.Millisecond)
	q.put(p(3, later), later)
	if out := q.drainFresh(nil, now.Add(50*time.Millisecond), 7); len(out) != 4 {
		t.Fatal("stale audio replayed", len(out))
	}
	q.put(p(4, later), later)
	if out := q.drainFresh(nil, later, 8); len(out) != 0 || len(q.queue) != 0 {
		t.Fatal("stale session played")
	}
}

func TestSyncRoute(t *testing.T) {
	resetVideoTests(t)
	for _, test := range []struct {
		host, method string
		status       int
	}{
		{localHost, http.MethodGet, 200}, {localHost, http.MethodPost, 403}, {"other.invalid", http.MethodGet, 403},
	} {
		r := httptest.NewRequest(test.method, "http://"+test.host+"/sync", nil)
		w := httptest.NewRecorder()
		serve(w, r)
		if w.Code != test.status {
			t.Fatal(test, w.Code)
		}
		if w.Code == 200 && (w.Body.String() != syncPage || w.Header().Get("Content-Type") != "text/html; charset=utf-8") {
			t.Fatal("wrong page")
		}
	}
}

// TestRelativeVideoGateLatency measures only the receiver's pacing decision,
// from availability of a complete JPEG to permission to write. The simulation
// has exact timers, no HTTP write cost, no network, and no rendering latency.
func TestRelativeVideoGateLatency(t *testing.T) {
	const count = 300
	start := time.Unix(1700000000, 0)
	for _, jitter := range []bool{false, true} {
		name := "even"
		if jitter {
			name = "jittered"
		}
		t.Run(name, func(t *testing.T) {
			var at [count + 2]time.Time // warm-up, measured arrivals, next arrival
			at[0] = start
			spacing := [...]time.Duration{25, 25, 50, 28, 30, 42}
			for i := 1; i < len(at); i++ {
				if jitter {
					at[i] = at[i-1].Add(spacing[(i-1)%len(spacing)] * time.Millisecond)
				} else {
					at[i] = start.Add(time.Duration(i) * time.Second / 30)
				}
			}
			if at[count].Sub(start) != 10*time.Second {
				t.Fatal("incorrect test cadence")
			}

			// PC 0.5 videoCursor.next, restricted to fresh distinct frames
			// in one session, reproducing its strict 31.25ms send gap.
			var sentAt time.Time
			old := func(now time.Time, f frame, id, reset uint64) ([]byte, time.Duration) {
				const interval = time.Second / 32
				if !sentAt.IsZero() && now.Sub(sentAt) < interval {
					return nil, interval - now.Sub(sentAt)
				}
				sentAt = now
				return f.data, 0
			}
			var current videoCursor
			for version, next := range []func(time.Time, frame, uint64, uint64) ([]byte, time.Duration){old, current.next} {
				var total, peak time.Duration
				delayed, dropped := 0, 0
				for i := 0; i <= count; i++ {
					f := frame{data: []byte{byte(i >> 8), byte(i)}, when: at[i]}
					id := uint64(i + 1)
					payload, wait := next(at[i], f, id, 1)
					if wait < 0 {
						t.Fatal("negative wait")
					}
					if wait > 0 {
						if payload != nil {
							t.Fatal("unexpected frame before deadline")
						}
						deadline := at[i].Add(wait)
						if !deadline.Before(at[i+1]) {
							dropped++
							continue // a newer complete frame would replace this one
						}
						var again time.Duration
						payload, again = next(deadline, f, id, 1)
						if again != 0 {
							t.Fatalf("frame %d still gated after deadline", i)
						}
					}
					if !bytes.Equal(payload, f.data) {
						t.Fatal("wrong frame", i)
					}
					if i == 0 {
						continue
					}
					if wait > 0 {
						delayed++
					}
					total += wait
					peak = max(peak, wait)
				}
				if dropped != 0 {
					t.Fatalf("PC 0.%d dropped %d frames", version+5, dropped)
				}
				t.Logf("PC 0.%d: delivered %d/%d, delayed %d, mean gate wait %.3f ms, max %.3f ms",
					version+5, count, count, delayed, float64(total)/count/float64(time.Millisecond), float64(peak)/float64(time.Millisecond))
				if jitter && version == 0 {
					if delayed != 200 || total != 1325*time.Millisecond || peak != 12500*time.Microsecond {
						t.Fatal("unexpected 0.5 reference timing")
					}
				} else if total != 0 {
					t.Fatal("unexpected gate wait")
				}
			}
		})
	}
}

func TestRealAudioBursts(t *testing.T) {
	for _, frames := range []int{144, 288} {
		var q pcmQueue
		now := time.Now()
		for i := 1; i <= 23; i++ {
			q.put(packet{seq: uint32(i), rate: 48000, epoch: 1, received: now, pcm: bytes.Repeat([]byte{byte(i)}, frames*4)}, now)
		}
		pcm := q.drainFresh(nil, now.Add(7*time.Millisecond), 1)
		if len(pcm) != 42*48*4 || len(q.queue) != 0 {
			t.Fatal("wrong backlog length", frames, len(pcm))
		}
		for idx, s := range pcm {
			want := byte(23 - (len(pcm)-1-idx)/(frames*4))
			if s != want {
				t.Fatal("burst window", frames, idx, s, want)
			}
		}
	}
}

func TestLargeAudioBufferOption(t *testing.T) {
	now := time.Now()
	q := pcmQueue{stable: true}
	for i := 0; i < 15; i++ {
		q.put(packet{seq: uint32(i), rate: 48000, epoch: 1, received: now, pcm: bytes.Repeat([]byte{byte(i)}, 288*4)}, now)
	}
	pcm := q.drainFresh(nil, now.Add(55*time.Millisecond), 1)
	if len(pcm) != 72*48*4 || pcm[0] != 3 || pcm[len(pcm)-1] != 14 {
		t.Fatal("stable mode did not preserve newest 72ms", len(pcm))
	}
}
