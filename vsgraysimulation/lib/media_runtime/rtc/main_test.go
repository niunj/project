package main

import (
	"bytes"
	"encoding/binary"
	"testing"
	"testing/iotest"
)

func packet(meta, body uint32, rest string) []byte {
	b := make([]byte, 8)
	binary.BigEndian.PutUint32(b, meta)
	binary.BigEndian.PutUint32(b[4:], body)
	return append(b, rest...)
}
func TestFrameBoundaries(t *testing.T) {
	a, b := packet(2, 3, "{}abc"), packet(2, 1, "{}x")
	r := iotest.OneByteReader(bytes.NewReader(append(a, b...)))
	for _, want := range [][]byte{a, b} {
		got, e := readFrame(r)
		if e != nil || !bytes.Equal(got, want) {
			t.Fatalf("frame %v: %v", got, e)
		}
	}
}
func TestRejectInvalidFrames(t *testing.T) {
	for _, bad := range [][]byte{nil, packet(0, 1, "a"), packet(1, 0, "b"), packet(65537, 1, ""), packet(1, 4194305, ""), packet(2, 3, "{}ab")} {
		if _, e := readFrame(bytes.NewReader(bad)); e == nil {
			t.Fatal("accepted invalid frame")
		}
	}
}
