# Application patterns (Glimmerdeep)

Glimmerdeep, the game Wiistero's examples are modelled on, builds a few application-level patterns on top of Trystero
rooms. They are not part of the Trystero wire protocol, so they live in `wiistero/patterns/patterns.hpp`, separate from
the `Room` API. Each pattern is plain logic with injected I/O and a thin adapter that binds it to a `Room`; host election,
heartbeat and relay fallback are unit tested in `tests/unit/test_api.cpp`.

| Pattern | Class | What it does |
| --- | --- | --- |
| Host election / migration | `HostElection` | Every peer computes the same host from the same join order; the lowest peer ID is the cross-peer-stable tie-break. When the host leaves, `onHostChanged` fires on everyone. Games that need Phaser-compatible ordering feed it `joinedAt` (use `wiistero::unixTime()`, which includes the clock correction, so a wrong console clock does not change the order). |
| Heartbeat / stale detection | `PeerHeartbeat` | Pings peers every 3 s and reports peers silent for more than 12 s, which is faster than waiting for the WebRTC connection to time out when a host process is killed without a clean leave. |
| Mesh with relay fallback | `RelayFallback` | Packets for a peer without a direct connection are wrapped in an envelope `{id, ttl, from, to, type, data}` and forwarded through directly connected peers (ttl 3, de-duplicated by `id`). One shared `Action` (e.g. `"relay"`) carries the envelopes. |
| Signaling backend failover | `ResilientRoom` | When every relay of the current backend fails (`relay-failed`), leaves and rejoins the same room code on the other backend (Nostr ⇄ MQTT) and calls your `setup` function again so actions and handlers are registered on the new `Room`. |

## Switching backends

One initialized `Client` serves both backends: `setStrategy(strategy, relayUrls)` changes the strategy and the relay
URL list together (an empty list means that backend's defaults), `setRelayUrls()` changes only the list, and
`reconnectWithStrategy(room, strategy, relayUrls)` does both and rejoins. Rooms that are already joined keep the relays
they started with.

```cpp
client.setStrategy(SignalingStrategy::MQTT, {"wss://broker.emqx.io:8084/mqtt"});
auto room = client.joinRoom("ABCD");        // same room code, other backend
```

`ResilientRoom::relayUrls` maps a strategy to its URLs, so failover works with custom relay lists too; the URLs the
client was configured with are recorded for its starting strategy. Do not destroy and re-create a `Client` to switch:
keep one and switch the room.

## Interoperability

All of this travels over ordinary Trystero actions (`makeAction`), so a Wiistero peer and a Trystero peer (browser or
Node) running the same pattern interoperate without changes to either library.
