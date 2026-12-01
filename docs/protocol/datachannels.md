# DataChannels

Source: `peer.mjs`, `peer-transport.mjs`, `data-limits.mjs`. Implementation: `src/webrtc/`.

* The offerer creates **one in-band (non-negotiated) data channel labelled `data`**, ordered and reliable. There are
  no other channels. The answerer uses the channel announced via `ondatachannel`.
* Only **binary** messages are used. Text messages are ignored.
* Frame size limits: 17 408 bytes until the room has bound its handler (pre-handshake), 65 536 afterwards.
  Up to 64 frames (10 s) may be buffered before a handler is bound; more drops the peer.
* Large transfers use 16 384-byte frames, or 65 536-byte frames when the SCTP association's max message size is
  ≥ 65 536 (signalled per offer, see [action-frames.md](action-frames.md)).
* Backpressure: senders pause while the channel's buffered amount is above `limits.maxBufferedBytesPerPeer`
  (Trystero waits on `bufferedamountlow` with threshold 65 535).
