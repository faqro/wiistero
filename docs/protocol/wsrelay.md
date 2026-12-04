# ws-relay strategy

Source: `@trystero-p2p/ws-relay` 0.27.0 (`dist/index.mjs`, `protocol.mjs`, `server.mjs`).
Implementation: `src/signaling/wsrelay/wsrelay.cpp`. Enable with `SignalingStrategy::WsRelay` (`<wiistero/transports/wsrelay.hpp>`).

ws-relay is Trystero's **self-hosted** strategy: a small pub/sub server speaking JSON over a plain WebSocket. It has **no default
relays**: `RelayConfig::urls` (`ws://` or `wss://`) is required, exactly like `relayConfig.urls` in Trystero. Wiistero reports the error
`relay-failed` ("this signaling strategy has no default relays") when none is given.

* **Transport.** One WebSocket per relay URL, text frames, no subprotocol.
* **Client → server.** JSON objects: `{"type":"subscribe","topic":T}`, `{"type":"unsubscribe","topic":T}`,
  `{"type":"publish","topic":T,"payload":P}`. `P` is the same string every other strategy carries (the encrypted signaling payload or an
  announcement).
* **Server → client.** `{"topic":T,"payload":P}` for every message published to a topic the socket subscribed to (including its own).
* **Topics.** The same hashed room/self topics as every strategy ([room-topics.md](room-topics.md)): base64url, so they satisfy the
  reference server's `^[A-Za-z0-9_-]+$` check (max 256 characters).
* **Connect.** On open Wiistero sends one `subscribe` for the self topic and one for the room topic, then replays the last announcement of
  each subscribed topic (after reconnects, as Trystero does). There are no acknowledgements, so a relay is ready as soon as the
  subscriptions are sent. No application-level keepalive exists; the WebSocket layer's own pings apply.
* **Limits of the reference server** (peers see the socket closed with code 1008 if they exceed them): 200 messages/second (burst 400), 128
  subscriptions per socket, 256 KiB per message.

Verified by `tests/interop/run-interop.mjs --strategy wsrelay --both-directions` against Trystero's own `createWsRelayServer` and
unmodified `@trystero-p2p/ws-relay` 0.27.0 peers (trickle, non-trickle and password rooms, both offer directions).

## Writing another strategy

A strategy is a subclass of `signaling::Relay` (`src/signaling/relay.hpp`): implement `onSocketOpen`, `onSocketMessage`,
`sendSubscription` and `sendPublish`, call `markReady()` when subscriptions are in place, replay announcements after reconnects, and add a
`make...Relay()` factory plus a `SignalingStrategy` value. `wsrelay.cpp` (about 80 lines) is the smallest example. Every new strategy
needs golden fixtures where it adds wire bytes, an interop scenario against the unmodified Trystero package for it, and a protocol
document like this one.
