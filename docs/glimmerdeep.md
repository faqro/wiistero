# Glimmerdeep feature map

Every Trystero feature, method and technology listed in `glimmerdeep-trystero-features.txt` and how Wiistero covers
it. "Test" names the automated check.

## Packages, strategies, configuration

| Glimmerdeep uses | Wiistero | Test |
| --- | --- | --- |
| `trystero` (Nostr) `joinRoom(config, roomId)` | `Client::joinRoom(roomId)` with `strategy = Nostr` | `run-interop` nostr |
| `@trystero-p2p/mqtt` `joinRoom` | `strategy = MQTT` | `run-interop` mqtt |
| `appId`, `roomId` (`gd-XXXX`, `gd-pad-NNNNNN`) | `WiisteroConfig::appId`, `joinRoom("gd-AB12")` | all |
| `trickleIce: false` | `cfg.trickleIce = false` | `run-interop` non-trickle |
| `rtcConfig.iceServers` (4 STUN) | `ice.useDefaultServers` (same 4 servers) | `ice_server_resolution_matches_spec` |
| `rtcConfig.iceCandidatePoolSize: 4` | `ice.candidatePoolSize` accepted, no effect | - |
| Static TURN (`VITE_TURN_*`) | `ice.additionalServers` (url + username + credential) | `ice_server_resolution_matches_spec` |
| Dynamic TURN credentials (HTTP, TTL cache) | fetch the credentials in game code, put them in `ice.additionalServers` before `joinRoom` (no credential is ever stored in the library) | - |
| 15 Nostr relays / 4 MQTT brokers, `relayConfig.urls` | `cfg.relay.urls` | `relay_selection_matches_trystero` |
| `relayConfig.redundancy = urls.length` | `cfg.relay.redundancy` / use all `urls` | `run-interop` |
| runtime switch nostr ⇄ mqtt on relay failure | `Client::reconnectWithStrategy`, `patterns::ResilientRoom` | `room_api_validation_and_unreachable_relays` (relay-failed) |

## Room API

| Trystero | Wiistero |
| --- | --- |
| `room.selfId`, `await room.getSelf()` | `room->getPeerId()`, `room->getSelf()` (synchronous: identity is created before `join`) |
| `room.getPeers()` | `room->getPeers()` / `getPeerInfos()` |
| `await room.ping(peerId)` | `room->ping(peerId, callback)` (round-trip over the data channel) |
| `room.makeAction<T>(name)` | `room->makeAction(name)` (text / `Json` / binary payloads) |
| `room.leave()` | `room->leave()` |
| `room.onPeerJoin(ctx)`, `onPeerLeave(ctx)` | `onPeerJoin`, `onPeerLeave` (`PeerEvent{peerId,userId}`) |
| `room.onError(err)` with `err.code` | `onError` (`ErrorInfo::code`: `relay-failed`, `peer-connect-failed`, …) |

## Actions and channels

`action.send(data)` → `Action::send(...)` (broadcast), `send(data, {target})` → `Action::sendTo(peerId, ...)` or
`SendOptions::targets`, `action.onMessage((data, ctx) => …)` → `Action::onMessage(handler(Payload, PeerContext))`,
`ctx.peerId` is the **authenticated** sender (identity handshake).

All Glimmerdeep action names (`lobby`, `start`, `pstate`, `wsync`, `rsync`, `attack`, `interact`, `playagain`,
`chat`, `relay`, `hello`, `welcome`, `state`, `btn`, `hud`) are ≤ 32 bytes and fit the action naming rules.
Payloads are JSON values or strings and travel as Trystero JSON/text frames; large ones (`wsync`) are chunked
automatically.

## Application patterns

| Pattern | Wiistero |
| --- | --- |
| Mesh with relay fallback (`relay` action, `ttl: 3`, `seenRelayIds`) | `patterns::RelayFallback` (unit-tested 3-node mesh) |
| Heartbeat: poll peers + `ping` every 3000 ms, 2500 ms timeout, stale after 12000 ms | `patterns::PeerHeartbeat` (defaults identical) |
| Deterministic host migration (earliest joined / lowest `peerId`) | `patterns::HostElection` |
| Backend failover | `patterns::ResilientRoom` |
| Steam lobby bridging via the `lobby` action | just another field in your `lobby` JSON payload |

Direct peers are visible through `getPeers()`; Wiistero never relays on its own (no `scale()`), exactly like Trystero
without the plugin, so the `relay` action pattern remains the application's choice.
