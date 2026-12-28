package main

import (
	"encoding/binary"
	"net/http"
	"time"
)

const (
	videoInterval   = time.Second / 32
	videoSlack      = 14 * time.Millisecond
	videoStale      = 2 * time.Second
	maxVideoClients = 3
)

// Count complete JPEG arrivals in the last rolling second. Two adjacent
// one-second UDP guard windows can contribute up to 2*1800 packets.
type frameCounter struct {
	arrivals  [3600]time.Time
	pos, size int
}

func (f *frameCounter) record(t time.Time) {
	f.arrivals[f.pos] = t
	f.pos = (f.pos + 1) % len(f.arrivals)
	if f.size < len(f.arrivals) {
		f.size++
	}
}
func (f *frameCounter) fps(now time.Time) int {
	i := f.pos
	for n := 0; n < f.size; n++ {
		i = (i + len(f.arrivals) - 1) % len(f.arrivals)
		if now.Sub(f.arrivals[i]) >= time.Second {
			return n
		}
	}
	return f.size
}

// mu protects the latest frame, cumulative ID, reset marker, rate and listeners.
// A wake-up contains no JPEG data. Each client takes the newest immutable frame
// when ready to write, even if many frames arrived while it was busy.
var (
	completed    frameCounter
	clearSerial  uint64
	videoClients = make(map[chan struct{}]struct{})
)

func notifyVideoLocked() {
	for ch := range videoClients {
		select {
		case ch <- struct{}{}:
		default:
		}
	}
}
func clearVideoLocked() {
	latest = frame{}
	completed.pos, completed.size = 0, 0
	clearSerial++
	notifyVideoLocked()
}

type videoCursor struct {
	lite             bool
	lastID, reset    uint64
	showing          bool
	phase, clearedAt time.Time
}

// Zero wait means write now. An empty payload is the clear/keepalive marker.
func (c *videoCursor) next(now time.Time, f frame, id, reset uint64) ([]byte, time.Duration) {
	changed := reset != c.reset
	c.reset = reset
	fresh := len(f.data) > 0 && now.Sub(f.when) < videoStale
	if !fresh || (changed && c.showing) {
		if !c.showing && !c.clearedAt.IsZero() && now.Sub(c.clearedAt) < time.Second {
			return nil, time.Second - now.Sub(c.clearedAt)
		}
		c.showing = false
		c.clearedAt = now
		return nil, 0
	}
	if c.showing && id == c.lastID {
		return nil, videoStale - now.Sub(f.when)
	}
	// Permit a small early arrival, but charge its entire frame period.
	// Long pauses never build up credits. Sustained output stays at 32 fps.
	if ahead := c.phase.Sub(now); ahead > videoSlack {
		return nil, ahead - videoSlack
	}
	if c.phase.Before(now) {
		c.phase = now
	}
	period := videoInterval
	if c.lite {
		period = time.Second / 15
	}
	c.phase = c.phase.Add(period)
	c.showing = true
	c.lastID = id
	return f.data, 0
}

// Each record is a little-endian uint32 payload length and that many JPEG
// bytes, or a length of zero to clear the display. No per-client frame FIFO.
func videoStream(w http.ResponseWriter, r *http.Request) {
	ch := make(chan struct{}, 1)
	mu.Lock()
	if len(videoClients) >= maxVideoClients {
		mu.Unlock()
		http.Error(w, "too many video listeners", http.StatusTooManyRequests)
		return
	}
	videoClients[ch] = struct{}{}
	cursor := videoCursor{reset: clearSerial, lite: r.URL.Query().Get("lite") == "1"}
	mu.Unlock()
	defer func() { mu.Lock(); delete(videoClients, ch); mu.Unlock() }()
	w.Header().Set("Content-Type", "application/octet-stream")
	w.WriteHeader(http.StatusOK)
	ctl := http.NewResponseController(w)
	timer := time.NewTimer(time.Hour)
	timer.Stop()
	defer timer.Stop()
	var header [4]byte
	for r.Context().Err() == nil {
		mu.Lock()
		f, id, reset := latest, state.Frames, clearSerial
		mu.Unlock()
		jpg, wait := cursor.next(time.Now(), f, id, reset)
		if wait > 0 {
			timer.Reset(wait)
			select {
			case <-r.Context().Done():
				return
			case <-ch:
				// Drain the outstanding timer on pre-1.23 Go as well.
				if !timer.Stop() {
					<-timer.C
				}
			case <-timer.C:
			}
			continue
		}
		binary.LittleEndian.PutUint32(header[:], uint32(len(jpg)))
		ctl.SetWriteDeadline(time.Now().Add(2 * time.Second))
		if _, err := w.Write(header[:]); err != nil {
			return
		}
		if len(jpg) > 0 {
			if _, err := w.Write(jpg); err != nil {
				return
			}
		}
		if ctl.Flush() != nil {
			return
		}
		ctl.SetWriteDeadline(time.Time{})
	}
}
