# SDP and ICE signaling

Source: `peer.mjs`. Implementation: `src/webrtc/peer.cpp`, `src/webrtc/libdatachannel_backend.cpp`.

* **Offer SDP** is a normal browser-compatible data-channel-only offer. In **trickle mode** (Trystero's default) the
  offer is sent immediately and ICE candidates follow as separate `candidate` messages whose plaintext is
  `JSON.stringify(RTCIceCandidate.toJSON())`:
  `{"candidate":"candidate:…","sdpMid":"0","sdpMLineIndex":0,"usernameFragment":"…"}`.
* **Non-trickle mode** (`trickleIce: false`, used by Glimmerdeep) waits until gathering finishes and sends one SDP
  with all candidates. The wait ends at the earliest of: gathering complete; 150 ms after the first candidate of the
  kind the ICE servers should yield (`relay` if TURN is configured, `srflx/relay/prflx` if STUN, else any); 15 s
  (`ice.gatheringTimeoutMs`).
* Either side may use either mode; they interoperate.
* Remote candidates that arrive before the remote description (or with a stale `usernameFragment`) are queued
  (max 128, ≤ 8192 chars each).
* Default ICE servers: `stun:stun.l.google.com:19302`, `stun1…`, `stun2…`, `stun:stun.cloudflare.com:3478`.
  `ice.additionalServers` is appended (Trystero's `turnConfig`); `ice.useDefaultServers=false` replaces the defaults
  (Trystero's `rtcConfig.iceServers`); `ice.relayOnly` sets `iceTransportPolicy: "relay"`.
* A connection in `disconnected` for 5 s, or `failed/closed`, closes the peer.

mDNS note: browsers hide host IPs behind `*.local` names. libjuice does not resolve mDNS, so two machines on the
same LAN rely on server-reflexive candidates (hairpin NAT) unless the browser exposes host candidates.
