// One authenticated viewport per helper. No listener, files or raw pixels.
// A credit allows the owner to enqueue one self-contained AVC access unit.
package main

import (
	"bufio"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"github.com/pion/webrtc/v4"
	"io"
	"os"
	"sync"
	"time"
)

func readFrame(r io.Reader) ([]byte, error) {
	var prefix [8]byte
	if _, err := io.ReadFull(r, prefix[:]); err != nil {
		return nil, err
	}
	h, n := binary.BigEndian.Uint32(prefix[:4]), binary.BigEndian.Uint32(prefix[4:])
	if h == 0 || h > 65536 || n == 0 || n > 4194304 {
		return nil, errors.New("invalid frame length")
	}
	b := make([]byte, 8+h+n)
	copy(b, prefix[:])
	_, err := io.ReadFull(r, b[8:])
	return b, err
}

func run() error {
	in := bufio.NewReaderSize(os.Stdin, 128*1024)
	line, err := in.ReadSlice('\n')
	if err != nil {
		return err
	}
	var offer webrtc.SessionDescription
	if err = json.Unmarshal(line, &offer); err != nil || offer.Type != webrtc.SDPTypeOffer {
		return errors.New("invalid offer")
	}
	var cfg webrtc.Configuration
	if servers := os.Getenv("VSGRAYSIM_RTC_ICE_SERVERS"); servers != "" {
		if err = json.Unmarshal([]byte(servers), &cfg.ICEServers); err != nil {
			return err
		}
	}
	pc, err := webrtc.NewPeerConnection(cfg)
	if err != nil {
		return err
	}
	defer pc.Close()
	opened := make(chan *webrtc.DataChannel, 1)
	closed := make(chan struct{}, 1)
	stop := func() {
		select {
		case closed <- struct{}{}:
		default:
		}
	}
	pc.OnConnectionStateChange(func(s webrtc.PeerConnectionState) {
		if s == webrtc.PeerConnectionStateFailed || s == webrtc.PeerConnectionStateClosed {
			stop()
		}
	})
	var output sync.Mutex
	send := func(v any) error {
		output.Lock()
		defer output.Unlock()
		return json.NewEncoder(os.Stdout).Encode(v)
	}
	pc.OnDataChannel(func(dc *webrtc.DataChannel) {
		if dc.Label() != "viewport-avc-v1" || !dc.Ordered() || dc.MaxRetransmits() != nil || dc.MaxPacketLifeTime() != nil {
			dc.Close()
			return
		}
		dc.OnClose(stop)
		// Only camera snapshots are accepted on this return channel. Identity
		// comes from the owning service, never from the remote payload.
		dc.OnMessage(func(m webrtc.DataChannelMessage) {
			if !m.IsString || len(m.Data) > 16384 || !json.Valid(m.Data) {
				stop()
				return
			}
			if err := send(map[string]json.RawMessage{"camera": m.Data}); err != nil {
				stop()
			}
		})
		dc.OnOpen(func() {
			select {
			case opened <- dc:
			default:
				dc.Close()
			}
		})
	})
	if err = pc.SetRemoteDescription(offer); err != nil {
		return err
	}
	answer, err := pc.CreateAnswer(nil)
	if err != nil {
		return err
	}
	gather := webrtc.GatheringCompletePromise(pc)
	if err = pc.SetLocalDescription(answer); err != nil {
		return err
	}
	select {
	case <-gather:
	case <-time.After(8 * time.Second):
		return errors.New("ICE gather timeout")
	}
	if err = send(pc.LocalDescription()); err != nil {
		return err
	}
	var dc *webrtc.DataChannel
	select {
	case dc = <-opened:
	case <-closed:
		return nil
	case <-time.After(20 * time.Second):
		return errors.New("channel timeout")
	}
	// Reliable ordered chunks preserve the frame metadata even for static views.
	// Apply back pressure before taking another frame from the latest-only mailbox.
	drained := make(chan struct{}, 1)
	dc.SetBufferedAmountLowThreshold(16384)
	dc.OnBufferedAmountLow(func() {
		select {
		case drained <- struct{}{}:
		default:
		}
	})
	frames := make(chan []byte)
	go func() {
		defer close(frames)
		for {
			b, e := readFrame(in)
			if e != nil {
				return
			}
			frames <- b
		}
	}()
	for {
		for dc.BufferedAmount() > 16384 {
			select {
			case <-drained:
			case <-closed:
				return nil
			case <-time.After(5 * time.Second):
				return errors.New("stalled receiver")
			}
		}
		if err = send(map[string]bool{"credit": true}); err != nil {
			return err
		}
		select {
		case <-closed:
			return nil
		case b, ok := <-frames:
			if !ok {
				return nil
			}
			for len(b) > 0 {
				n := min(len(b), 16384)
				if err = dc.Send(b[:n]); err != nil {
					return err
				}
				b = b[n:]
			}
		}
	}
}
func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
