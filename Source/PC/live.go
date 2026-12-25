// Optional OBS Media Source. Copy Wii U JPEGs and 48 kHz stereo PCM into a
// non-seekable Matroska stream. No WebView, transcoder or external process.
package main

import (
	"bytes"
	"encoding/binary"
	"image"
	"image/jpeg"
	"math"
	"net/http"
	"sync"
	"time"
)

// Four-byte EBML size VINTs are ample for the <= 307200-byte payloads.
func mkvSize(b []byte, n int) []byte {
	return binary.BigEndian.AppendUint32(b, 0x10000000|uint32(n))
}

func mkvNumber(n uint32) []byte {
	b := binary.BigEndian.AppendUint32(nil, n)
	for len(b) > 1 && b[0] == 0 {
		b = b[1:]
	}
	return b
}

func mkvElement(id uint32, values ...[]byte) []byte {
	data := bytes.Join(values, nil)
	return append(mkvSize(mkvNumber(id), len(data)), data...)
}

func mkvHeader(width, height int) []byte {
	e := mkvElement
	u := func(id, v uint32) []byte { return e(id, mkvNumber(v)) }
	h := e(0x1a45dfa3, u(0x4286, 1), u(0x42f7, 1), u(0x42f2, 4), u(0x42f3, 8),
		e(0x4282, []byte("matroska")), u(0x4287, 4), u(0x4285, 2))
	// Unknown segment length. TimestampScale is 1 ms.
	h = append(h, 0x18, 0x53, 0x80, 0x67, 1, 255, 255, 255, 255, 255, 255, 255)
	h = append(h, e(0x1549a966, u(0x2ad7b1, 1000000), e(0x4d80, []byte("PadLink")), e(0x5741, []byte("PadLink")))...)
	video := e(0xae, u(0xd7, 1), u(0x73c5, 1), u(0x83, 1), u(0x9c, 0), e(0x86, []byte("V_MJPEG")),
		u(0x23e383, 33333333), e(0xe0, u(0xb0, uint32(width)), u(0xba, uint32(height))))
	audio := e(0xae, u(0xd7, 2), u(0x73c5, 2), u(0x83, 2), u(0x9c, 0), e(0x86, []byte("A_PCM/INT/LIT")),
		e(0xe1, e(0xb5, binary.BigEndian.AppendUint64(nil, math.Float64bits(48000))), u(0x9f, 2), u(0x6264, 16)))
	return append(h, e(0x1654ae6b, video, audio)...)
}

// Each cluster contains one independent SimpleBlock. This keeps writes
// bounded and lets us flush new images immediately without copying them.
func mkvBlock(w http.ResponseWriter, track byte, ms, pts int64, payload []byte) error {
	var buf [27]byte
	b := append(buf[:0], 0x1f, 0x43, 0xb6, 0x75)
	b = mkvSize(b, 19+len(payload))
	b = append(b, 0xe7, 0x88)
	b = binary.BigEndian.AppendUint64(b, uint64(ms))
	b = mkvSize(append(b, 0xa3), 4+len(payload))
	b = append(b, 0x80|track)
	b = binary.BigEndian.AppendUint16(b, uint16(pts-ms))
	b = append(b, 0x80)
	if _, err := w.Write(b); err != nil {
		return err
	}
	_, err := w.Write(payload)
	return err
}

// A blank JPEG clears the previous title on STOP, SWITCH or signal loss.
// Encode once, only if this endpoint is actually used.
var mkvBlank = sync.OnceValue(func() []byte {
	img := image.NewYCbCr(image.Rect(0, 0, 854, 480), image.YCbCrSubsampleRatio420)
	for i := range img.Cb {
		img.Cb[i] = 128
		img.Cr[i] = 128
	}
	var b bytes.Buffer
	_ = jpeg.Encode(&b, img, nil)
	return b.Bytes()
})

// Keep sample timestamps contiguous despite normal jitter. Limit bursts to
// one queue horizon ahead of real time and re-anchor after a long stall.
type mkvClock struct{ samples int64 }

func (c *mkvClock) audio(ms int64, pcm []byte) (int64, []byte) {
	at := ms * 48
	const limit = 42 * 48
	if c.samples < at-limit {
		c.samples = at
	}
	if c.samples > at+limit {
		return 0, nil
	}
	if len(pcm) == 0 {
		if c.samples != 0 && c.samples > at-24*48 {
			return 0, nil
		}
		pcm = mkvSilence[:]
		if c.samples == 0 {
			pcm = pcm[:6*48*4]
		}
	}
	pts := c.samples / 48
	c.samples += int64(len(pcm) / 4)
	return pts, pcm
}

var mkvSilence [24 * 48 * 4]byte

func liveStream(w http.ResponseWriter, r *http.Request) {
	v := make(chan struct{}, 1)
	a := make(chan packet, audioBacklog)
	mu.Lock()
	if len(videoClients) >= maxVideoClients || len(listeners) >= 2 {
		mu.Unlock()
		http.Error(w, "close an unused PadLink source", http.StatusTooManyRequests)
		return
	}
	videoClients[v] = struct{}{}
	listeners[a] = true
	cursor := videoCursor{reset: clearSerial}
	width, height := state.Width, state.Height
	if len(latest.data) == 0 || time.Since(latest.when) >= videoStale || width < 1 || height < 1 {
		width, height = 854, 480
	}
	mu.Unlock()
	defer func() { mu.Lock(); delete(videoClients, v); delete(listeners, a); mu.Unlock() }()

	w.Header().Set("Content-Type", "video/x-matroska")
	w.Header().Set("Accept-Ranges", "none")
	ctl := http.NewResponseController(w)
	ctl.SetWriteDeadline(time.Now().Add(2 * time.Second))
	if _, err := w.Write(mkvHeader(width, height)); err != nil {
		return
	}
	tick := time.NewTicker(audioTick)
	defer tick.Stop()
	var q pcmQueue
	var clock mkvClock
	body := make([]byte, 0, (audioHorizon+1)*maxAudioBytes)
	start := time.Now()
	audioDue := true
	var lastBlank time.Time
	var nextVideoMS int64
	for r.Context().Err() == nil {
		mu.Lock()
		f, id, epoch := latest, state.Frames, clearSerial
		mu.Unlock()
		now := time.Now()
		ms := now.Sub(start).Milliseconds()
		jpg, wait := cursor.next(now, f, id, epoch)
		// Keep video parsers moving even if OBS opens before the first game.
		if len(jpg) == 0 && !cursor.showing && (wait == 0 || now.Sub(lastBlank) >= 100*time.Millisecond) {
			jpg = mkvBlank()
			lastBlank = now
		}
		var pcm []byte
		var pts int64
		if audioDue {
			audioDue = false
			body = q.drainFresh(body, now, epoch)
			pts, pcm = clock.audio(ms, body)
		}
		if len(jpg) > 0 || len(pcm) > 0 {
			ctl.SetWriteDeadline(time.Now().Add(2 * time.Second))
			if len(jpg) > 0 {
				// A SWITCH clear and the next live frame may be under 1 ms apart.
				ptsVideo := max(nextVideoMS, ms)
				if mkvBlock(w, 1, ms, ptsVideo, jpg) != nil {
					return
				}
				nextVideoMS = ptsVideo + 1
			}
			if len(pcm) > 0 && mkvBlock(w, 2, ms, pts, pcm) != nil {
				return
			}
			if ctl.Flush() != nil {
				return
			}
			ctl.SetWriteDeadline(time.Time{})
		}
		select {
		case <-r.Context().Done():
			return
		case <-v:
		case p := <-a:
			if p.rate == 48000 {
				q.put(p, time.Now())
			}
		case <-tick.C:
			audioDue = true
		}
	}
}
