# Configuration reference

A `Client` is configured with one `WiisteroConfig` (declared in [`<wiistero/config.hpp>`](../../include/wiistero/config.hpp)), passed to its
constructor. The configuration is copied; `Client::setStrategy` and `setRelayUrls` are the only things you can change afterwards.

```cpp
WiisteroConfig config;
config.appId = "my-game";
config.strategy = SignalingStrategy::Nostr;
config.limits.maxPeers = 4;
Client client(config);
```

## WiisteroConfig

| Field | Type | Default | Description |
| --- | --- | --- | --- |
| `appId` | `std::string` | empty | your application's identifier. Peers only meet inside the same app ID. For Supabase it is the project URL and for Firebase the database URL |
| `password` | `std::string` | empty | optional room password (PBKDF2-SHA256, 600 000 iterations); must match on every peer ([security](../guides/security.md#room-passwords)) |
| `strategy` | `SignalingStrategy` | `Nostr` | how peers find each other ([signaling](../guides/signaling.md)) |
| `relay` | `RelayConfig` | | [signaling servers](#relayconfig) |
| `ice` | `IceConfig` | | [STUN/TURN and ICE](#iceconfig) |
| `tls` | `TlsConfig` | | [certificate verification](#tlsconfig) |
| `limits` | `ResourceLimits` | | [resource caps](#resourcelimits) |
| `clock` | `ClockConfig` | | [wall-clock handling](#clockconfig) |
| `trickleIce` | `bool` | `true` | Trystero's `trickleIce`. `false` waits for ICE gathering to finish and sends one complete SDP |
| `persistentIdentity` | `bool` | `true` | reuse one user ID across sessions. Needs `identityPath` or `identityStorage` |
| `identityPath` | `std::string` | empty | file the user key is loaded from and saved to. Empty and no `identityStorage`: the identity is ephemeral |
| `identityStorage` | `IdentityStorage` | | `load(std::string& key)` and `save(const std::string& key)` hooks instead of a file |
| `identityKey` | `std::string` | empty | import a specific identity (a `trystero_uk_...` key exported by Trystero) |
| `maxUsers` | `uint32_t` | 0 | cap on distinct users in the room (Trystero's `maxUsers`). 0 = unlimited |
| `passive` | `bool` | `false` | listen for announcements but never announce yourself (Trystero's `passive`) |
| `useWorkerThread` | `bool` | `true` | run networking on a dedicated worker thread. `false` runs it inside `update()`. Callbacks only ever run from `update()` |

### SignalingStrategy

`Nostr` (default), `MQTT`, `WsRelay`, `Supabase`, `Firebase`, `Torrent`, `Custom`. See [Signaling strategies](../guides/signaling.md).

## RelayConfig

`config.relay`.

| Field | Default | Description |
| --- | --- | --- |
| `urls` | empty | replaces the default relay/broker list (`ws://` or `wss://`). **Required** for `WsRelay`; for `Custom` the entries are handed to `customFactory`; ignored for Supabase and Firebase |
| `redundancy` | 0 | how many default relays to use. 0 = the strategy's default (5 for Nostr, 4 for MQTT, 3 for Torrent). Ignored when `urls` is set |
| `automaticReconnect` | `true` | reconnect to relays with exponential back-off |
| `warnOnRelayFailure` | `true` | log a warning when a relay fails |
| `supabaseKey` | empty | Supabase: the project's anon (public) key. Required for `Supabase` |
| `firebasePath` | empty | Firebase: the node under which rooms live; empty means `__trystero__` |
| `firebaseAuth` | empty | Firebase: an ID token or database secret sent as the `auth` query parameter. Empty = unauthenticated access |
| `customFactory` | unset | Custom: creates the `TopicTransport` for one entry of `urls` (or one transport with an empty URL when `urls` is empty). Called on the networking thread when a room is joined |

## IceConfig

`config.ice`. ICE finds a network path between two peers.

| Field | Default | Description |
| --- | --- | --- |
| `useDefaultServers` | `true` | use Google (3 servers) and Cloudflare STUN, Trystero 0.27.0's defaults. `false` replaces them (Trystero's `rtcConfig.iceServers`) |
| `additionalServers` | empty | extra STUN/TURN servers, appended after the defaults (Trystero's `turnConfig`) |
| `relayOnly` | `false` | only use relayed (TURN) candidates: `iceTransportPolicy = "relay"`. Hides your address from peers; needs a TURN server |
| `dtlsRole` | `DtlsRole::Client` | `Client`: offers say `a=setup:active` so Wiistero is always the DTLS client (works around a Chrome ClientHello fragmentation issue). `Standard`: spec-conformant `actpass` |
| `gatheringTimeoutMs` | 15000 | the longest non-trickle ICE gathering waits |
| `candidatePoolSize` | 0 | accepted for parity with browsers; no effect |
| `verboseLogging` | `false` | forward libdatachannel/libjuice per-packet diagnostics to the log handler at `Debug` level. Very chatty; takes effect at the first connection |

`IceServer`: `std::vector<std::string> urls` (`stun:`, `stuns:`, `turn:` or `turns:`), `username`, `credential`.

```cpp
IceServer turn;
turn.urls = {"turn:turn.example.com:3478", "turns:turn.example.com:5349"};
turn.username = "short-lived-user";
turn.credential = "short-lived-secret";      // never hard-code these in a shipped game
config.ice.additionalServers.push_back(turn);
```

## TlsConfig

`config.tls`.

| Field | Default | Description |
| --- | --- | --- |
| `verifyPeer` | `true` | verify the certificates of `wss://` relays. Turn off only for debugging |
| `caBundlePem` | empty | PEM bundle of trusted CAs. Empty = the platform's trust store where one exists. **Platforms without one (consoles) need a bundle** (for example Mozilla's `cacert.pem`) or `verifyPeer = false` |

## ResourceLimits

`config.limits`. These are Wiistero limits, not protocol constants. Guidance: [Tuning](../guides/tuning.md).

| Field | Default | Description |
| --- | --- | --- |
| `maxPeers` | 8 | most simultaneous remote peers (connected or handshaking); more are dropped |
| `maxQueuedMessages` | 4096 | action deliveries buffered between `update()` calls; beyond it messages are dropped and `message-queue-full` is reported |
| `maxMessageBytes` | 1 MiB | largest single action payload sent or accepted (Trystero's own default is 256 MiB) |
| `maxPendingConnections` | 64 | half-open WebRTC negotiations tolerated at once |
| `maxBufferedBytesPerPeer` | 512 KiB | per-peer data-channel send buffer high-water mark; senders pause above it |
| `maxReceiveBytes` | 4 MiB | total bytes reserved for in-flight chunked receives across all peers |

## ClockConfig

`config.clock`. Nostr events carry a creation time and peers subscribe with `since: now`, so a clock that is off by hours makes a peer
invisible. Some consoles store local time without a time zone.

| Field | Default | Description |
| --- | --- | --- |
| `offsetSeconds` | 0 | seconds added to the system clock. Non-zero pins the correction and turns relay learning off |
| `syncFromRelays` | `true` | learn the correction from the HTTP `Date` header of relay connections (ignored when `offsetSeconds` is non-zero) |

On a correctly configured PC the correction is 0 and nothing changes on the wire. `wiistero::unixTime()` returns the corrected time.

## IdentityStorage

`load` is `std::function<bool(std::string& userKey)>` and `save` is `std::function<bool(const std::string& userKey)>`. If both are
unset and `identityPath` is empty the identity is ephemeral.

## A complete example

```cpp
WiisteroConfig config;
config.appId = "my-game";
config.password = "room secret";                          // optional
config.strategy = SignalingStrategy::WsRelay;
config.relay.urls = {"wss://relay.example.com/"};
config.identityPath = "sd:/mygame/identity.key";          // persistent userId
config.limits.maxPeers = 4;
config.tls.caBundlePem = /* contents of cacert.pem, on a console */ "";
config.clock.syncFromRelays = true;                       // the default
config.ice.additionalServers.push_back(turn);
```
