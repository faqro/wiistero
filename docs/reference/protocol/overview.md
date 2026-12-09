# Protocol overview (Trystero 0.27.0)

Wiistero implements the wire protocol of the **published Trystero 0.27.0 npm packages**. They are the source of
truth for every byte described in this directory.

| Package | Version | `dist.shasum` (npm) |
| --- | --- | --- |
| `trystero` | 0.27.0 | `2f3209d7fc5cb9eac7d10d18c6d5e4681f5567f0` |
| `@trystero-p2p/core` | 0.27.0 | `b3bb6261430d5533a155ec464bc8f817152ba85b` |
| `@trystero-p2p/nostr` | 0.27.0 | `376de47ac23bcfe7a6761171ea5477feaf0810c4` |
| `@trystero-p2p/mqtt` | 0.27.0 | `437a6a99c69f89fd394d91f5fdbf7602d8945bcc` |

`tests/fixtures/generate.mjs` imports these exact packages (pinned in `tests/interop/package.json`) and writes
golden fixtures to `tests/fixtures/generated/`. The C++ unit tests then check Wiistero against those fixtures.

## Layers

```
 game  ──  Room / Action (public API)
            │
 core      peer sessions, handshake, activation, request/response, events          src/core
 protocol  topics, signal crypto, identity, handshake, v3 action frames            src/protocol
 signaling Nostr relay / MQTT broker (WebSocket + TLS)                             src/signaling
 webrtc    libdatachannel backend + Trystero's peer.ts semantics                   src/webrtc
 platform  sockets, entropy, trust store (Platform SPI; a module per platform)     src/platform, platforms/
```

## Connection life cycle (what actually happens)

1. **Announce.** Every peer subscribes to two topics (root topic of the room, its own peer topic) on each relay
   and publishes `{"peerId": <id>}` to the root topic at t = 0, +233 ms, +533 ms, +1333 ms, +5333 ms, then every
   60 s ([announcements.md](announcements.md)).
2. **Role.** The peer with the *lower* peer ID creates the offer. The other side nudges it with a direct ping
   (`{"peerId"}` to the offerer's peer topic) when it sees an announcement.
3. **Offer / answer / candidates** are JSON messages sent to the other peer's topic, with the SDP encrypted with
   AES-256-GCM ([signaling-encryption.md](signaling-encryption.md), [sdp-ice.md](sdp-ice.md)).
4. **WebRTC** connects (ICE, DTLS, SCTP) and the offerer's in-band data channel labelled `data` opens
   ([datachannels.md](datachannels.md)).
5. **Handshake.** Over that channel both sides run the DTLS-bound, dual-signature identity handshake
   ([identity.md](identity.md), [handshake.md](handshake.md)); only then is the peer *active*
   (`onPeerJoin`, `onUserJoin`).
6. **Actions** travel as version-3 frames ([action-frames.md](action-frames.md)).

See [compatibility.md](compatibility.md) for what is and is not supported.
