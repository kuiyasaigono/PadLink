package main

import "time"

const (
	audioHorizon  = 15
	audioBacklog  = 16
	audioTick     = 7 * time.Millisecond
	maxAudioAge   = 42 * time.Millisecond
	maxAudioBytes = 1152
)

// A slow listener must not block the UDP reader or keep a stale FIFO.
// Only the receiver writes, while each client reads its own channel.
func offerAudio(ch chan packet, p packet) {
	select {
	case ch <- p:
		return
	default:
	}
	select {
	case <-ch:
	default:
	}
	select {
	case ch <- p:
	default:
	}
}

// The generation marks title/session boundaries even when a game reuses the
// UDP source port and starts its audio sequence counter at zero again.
type pcmQueue struct {
	queue    map[uint32]packet
	next, hz uint32
	epoch    uint64
	prevLen  int
	last     time.Time
	hold     bool
	stable   bool
}

func (q *pcmQueue) ageLimit() time.Duration {
	if q.stable {
		return 72 * time.Millisecond
	}
	return maxAudioAge
}

func (q *pcmQueue) put(p packet, now time.Time) {
	if len(p.pcm) == 0 || len(p.pcm) > maxAudioBytes || len(p.pcm)%4 != 0 {
		return
	}
	if p.received.IsZero() {
		p.received = now
	}
	if now.Sub(p.received) > q.ageLimit() {
		return
	}
	if q.queue == nil {
		q.queue = make(map[uint32]packet)
	}
	delta := int32(p.seq - q.next)
	if p.epoch != q.epoch || p.rate != q.hz || now.Sub(q.last) > q.ageLimit() || delta > 2*audioHorizon || (delta > 6 && len(q.queue) == 0) {
		clear(q.queue)
		q.epoch = p.epoch
		q.next = p.seq
		q.hz = p.rate
		q.prevLen = 0
		q.hold = false
	} else if delta > audioHorizon {
		// A burst is not a session change. Move the window just enough
		// to retain the most recent contiguous 3 or 6 ms packets.
		for delta > audioHorizon {
			delete(q.queue, q.next)
			q.next++
			delta--
		}
		q.hold = false
		q.prevLen = 0
	} else if delta < 0 {
		// Do not refresh the timeout for old packets.
		return
	}
	q.last = p.received
	q.queue[p.seq] = p
}

// Prune old fragments before writing, including after a blocked Flush.
// Jump over abandoned audio instead of rebuilding the lost time as silence.
func (q *pcmQueue) drainFresh(body []byte, now time.Time, epoch uint64) []byte {
	if epoch != q.epoch {
		clear(q.queue)
		q.last = time.Time{}
		return body[:0]
	}
	dropped := false
	nearest := uint32(audioHorizon + 1)
	for seq, p := range q.queue {
		if now.Sub(p.received) > q.ageLimit() {
			delete(q.queue, seq)
			dropped = true
			continue
		}
		if delta := seq - q.next; delta < nearest {
			nearest = delta
		}
	}
	if dropped {
		q.hold = false
		q.prevLen = 0
		if len(q.queue) == 0 {
			q.last = time.Time{}
		} else {
			q.next += nearest
		}
	}
	body = q.drain(body)
	// Limit by time as well as count. The sender can interleave single
	// 3 ms blocks and combined 6 ms blocks during a JPEG transfer.
	limit := int(q.hz) * int(q.ageLimit()/time.Millisecond) / 1000 * 4
	if len(body) > limit {
		copy(body, body[len(body)-limit:])
		body = body[:limit]
	}
	return body
}

func (q *pcmQueue) drain(body []byte) []byte {
	body = body[:0]
	// Bound both work and output per tick, even when sequence numbers wrap.
	for i := 0; i <= audioHorizon && len(q.queue) > 0; i++ {
		p, ok := q.queue[q.next]
		if ok {
			body = append(body, p.pcm...)
			delete(q.queue, q.next)
			q.prevLen = len(p.pcm)
			q.hold = false
		} else {
			if !q.hold && len(q.queue) < 3 {
				q.hold = true
				return body
			}
			body = append(body, make([]byte, q.prevLen)...)
		}
		q.next++
	}
	// Every accepted packet is within [next, next+audioHorizon].
	// Discard unexpected residue rather than chasing a stale counter.
	if len(q.queue) > 0 {
		clear(q.queue)
	}
	return body
}
