package main

import "time"

const (
	fragmentBytes    = 1200
	maxFragments     = 256
	fragmentLifetime = 150 * time.Millisecond
)

// One slot per recent sequence, indexed modulo four. Newer frames can
// always make progress, including after a run of incomplete packets.
type fragments [4]partial

type partial struct {
	seq              uint32
	count, left, end int
	seen             [maxFragments / 64]uint64
	data             []byte
	started          time.Time
}

// Copy each fragment directly to its final offset. A complete JPEG owns
// its bytes permanently. Recycle only buffers that were never published.
func (pool *fragments) add(seq uint32, i, k int, chunk []byte, now time.Time) []byte {
	if k < 1 || k > maxFragments || i < 0 || i >= k || len(chunk) == 0 || len(chunk) > fragmentBytes || (i+1 < k && len(chunk) != fragmentBytes) {
		return nil
	}
	f := &pool[seq%uint32(len(pool))]
	if f.count == 0 || f.seq != seq {
		if f.count != 0 && int32(seq-f.seq) <= 0 {
			return nil
		}
		buf := f.data
		if cap(buf) < k*fragmentBytes {
			buf = make([]byte, k*fragmentBytes)
		}
		*f = partial{seq: seq, count: k, left: k, data: buf[:k*fragmentBytes], started: now}
	} else if f.left == 0 || f.count != k || now.Sub(f.started) >= fragmentLifetime {
		return nil
	}
	word, bit := i/64, uint64(1)<<uint(i%64)
	if f.seen[word]&bit != 0 {
		return nil
	}
	f.seen[word] |= bit
	copy(f.data[i*fragmentBytes:], chunk)
	if i+1 == k {
		f.end = i*fragmentBytes + len(chunk)
	}
	f.left--
	if f.left != 0 {
		return nil
	}
	jpg := f.data[:f.end:f.end]
	f.data = nil
	return jpg
}
