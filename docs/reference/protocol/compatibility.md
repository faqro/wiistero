# Compatibility

## Verified (automated, against the unmodified Trystero 0.27.0 packages)

| Area | How it is verified |
| --- | --- |
| Topics, signal encryption, passwords, identity, relay selection, Nostr BIP-340 | golden fixtures (`tests/unit/test_fixtures.cpp`) |
| Action frames: byte-identical encoding, decoding, chunked transfers | golden fixtures |
| Discovery, WebRTC, authenticated handshake, actions, request/response, ping, leave | `tests/interop/run-interop.mjs` |
| Both offer directions, trickle and non-trickle ICE, password rooms | same, `--both-directions` |
| Nostr, MQTT, ws-relay, **Supabase, Torrent and Firebase** over local servers (ws-relay: Trystero's reference server; Torrent: the real `bittorrent-tracker`; Firebase: the RTDB emulator; Supabase: a Phoenix mock; see their pages in this folder), and Nostr/MQTT over the real public relays/brokers with TLS verification | same, `--public` (the other strategies have no public relays to test against) |
| Wrong password, malformed signaling, relay restart/rejoin, room-full both ways, TLS trust/untrusted, ordered floods, abrupt disconnect | `tests/interop/run-robustness.mjs` |
| The same interop scenario with the **Wii (PowerPC) and 3DS builds** as the peer, run in the Dolphin and Azahar emulators: Nostr and MQTT, trickle/non-trickle, password rooms, both directions, public relays over `wss://` | `tests/hardware/run-hardware.mjs` in this repository, with the console apps from [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) ([Testing a platform](../../platform-development/testing.md), [Wii](../../platforms/wii.md), [3DS](../../platforms/3ds.md)) |

The Trystero side runs on Google's libwebrtc (`@roamhq/wrtc`, the engine inside Chromium), the Wiistero side on
libdatachannel + mbedTLS.

## Differences from Trystero you can observe

* **Wall clock.** Nostr events are timestamped, and peers subscribe with `since: now`. Wiistero uses a corrected clock
  (`ClockConfig`, learned from relays' HTTP `Date` header by default) because the Wii's clock holds local time rather
  than UTC. On a correctly configured PC the correction is 0 and nothing changes on the wire.
* `message-queue-full` (above) and the `ResourceLimits` caps are Wiistero limits, not protocol constants.

## Supported Trystero features

`joinRoom` (`appId`, `password`, `trickleIce`, `rtcConfig.iceServers`/`turnConfig` equivalents, `relayConfig.urls` /
`redundancy`, `maxUsers`, `passive`, user identity import/export), Nostr, MQTT, ws-relay, [Supabase](supabase.md), [Torrent](torrent.md) and [Firebase](firebase.md) strategies (plus a custom one through `TopicTransport`), `getSelf`, `getPeers`,
`getUsers`, `ping`, `leave`, `onPeerJoin/Leave`, `onUserJoin/Leave`, `onError` (codes `relay-failed`,
`peer-connect-failed`, `decrypt-failed`, `handshake-failed`, `room-full`, `peer-error`; Wiistero adds `message-queue-full` when `update()` is too slow and incoming messages had to be dropped), `makeAction` with text /
JSON / binary, broadcast and targeted `send`, `onMessage(data, {peerId, userId, metadata})`, metadata, progress,
`onReceive` gates, cancellation, request/response (`kind:"request"`).

## Not implemented (separate milestones)

* media streams (`addStream`, tracks), `makeState` / `makeUserState`, `roles()` and moderation, `scale()` overlay
  routing, the IPFS strategy (Trystero's package stops at 0.26.0 and needs libp2p), self-certifying room IDs. To add a strategy see
  [wsrelay.md](wsrelay.md); to use your own backend without touching the library see `wiistero/transports/custom.hpp`.
* Peers that use `scale()` or `makeState` are untested: Wiistero ignores their `@_state` frames and does not take
  part in overlay routing, so only direct (full-mesh) connections are supported.
* Reconnecting an existing WebRTC connection (ICE restart) is not performed; a failed peer is re-established through
  a fresh announcement/offer cycle, exactly like Trystero.

## Strategy matching

Nostr rooms and MQTT rooms never see each other. Both sides need the same `appId`, room ID, strategy and password.
