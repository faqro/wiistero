# Concepts

This page explains the model behind Wiistero. It is short on code; the [quick start](../getting-started/quick-start.md) and the
[tutorial](../getting-started/first-game.md) show it in use, and the [API reference](../reference/api.md) lists every function.

## The big picture

```
 your game ── Client ── Room ── Action
                          │
          signaling relays (Nostr, MQTT, ...)         WebRTC data channels
          "who is in room X?"                         peer ⇄ peer, direct
```

1. A **room** is a name that players share. Everyone who joins the same *app ID + room ID + signaling strategy + password* ends up in
   the same room.
2. **Signaling** is how peers find each other: they exchange small encrypted messages through public relays (or a backend of your
   choice). Signaling carries no game data.
3. Peers then connect directly with **WebRTC** (ICE, DTLS and SCTP data channels), including NAT traversal with STUN, and optionally TURN.
4. Game data flows over those direct channels through **actions**.

Because this is Trystero's protocol, the other end of any connection can be a browser, or Wiistero on another platform.

## Client

A `Client` owns what is shared by all rooms: the configuration, the networking worker thread and your identity. Create one per
program, call `initialize()` once, and keep it alive as long as you want to be online. `initialize()` never blocks on the network; it
starts the worker and returns. `shutdown()` leaves every room and stops the worker.

```cpp
Client client(config);
client.initialize();
auto room = client.joinRoom("lobby");
```

## Room

A `Room` is one joined Trystero-compatible room: the peers in it, the actions you created in it and its events. `joinRoom` returns a
`std::shared_ptr<Room>` (or null if the configuration is invalid or you already joined that room ID with this app ID). One client can join
several rooms at the same time.

`leave()` tells the peers you are going and closes every connection. After `leave()` the same room ID can be joined again.

Events (each `on...` function returns an `Unsubscribe` you can call to remove the handler):

| Event | Fires when |
| --- | --- |
| `onPeerJoin` / `onPeerLeave` | an authenticated peer connection appears or disappears |
| `onUserJoin` / `onUserLeave` | the first connection of a user appears, or its last one disappears |
| `onError` | something went wrong; `ErrorInfo::code` says what ([error codes](../reference/api.md#errors)) |
| `onConnectionState` | a peer's WebRTC connection changed state (`New`, `Connecting`, `Connected`, ...) |
| `onRelayState` | a signaling relay connected, disconnected or failed |

## Peers and users

Two identifiers describe the other side of a connection, and the difference matters:

* A **peer ID** names one *connection*: one device, one session in one room. It changes every time someone joins.
* A **user ID** names an *identity*: a key pair that can be kept between sessions (`WiisteroConfig::identityPath`). One user can have
  several peers (the same player on two devices), and `getUsers()` maps user IDs to their peer IDs.

Use the peer ID to address messages (`sendTo(peerId, ...)`) and the user ID to recognize a returning player. Both are derived from keys, so
they are **verified**: a peer cannot claim someone else's ID. See [Identity and security](security.md).

## Actions

An **action** is a named message channel in a room: `room->makeAction("chat")`. Peers that create an action with the same name can send
each other messages on it. A message's payload is one of three kinds, matching Trystero's wire formats:

| Kind | Type | Use for |
| --- | --- | --- |
| Text | `std::string` (UTF-8) | chat, commands |
| JSON | `wiistero::Json` | small structured data (positions, events) |
| Binary | `std::vector<uint8_t>` | files, snapshots, your own packed formats |

Actions can broadcast or target peers, carry metadata, report progress and be cancelled; large payloads are split into chunks and
reassembled for you; and a **request action** adds request/response. Names are 1 to 32 UTF-8 bytes and must not start with `@_`.
Details: [Actions and messaging](actions.md).

## The `update()` loop and threading

Wiistero runs its networking on a worker thread. **Your callbacks never run there.** They are queued and run inside `Client::update()`
(or `Room::update()`), on the thread that calls it. Consequences:

* Call `client.update()` regularly, typically once per frame. Between calls, incoming messages wait in a bounded queue
  (`limits.maxQueuedMessages`); if it overflows the library drops messages and reports `message-queue-full`.
* Your game state needs no locks as long as you touch it from the thread that calls `update()`.
* The API (`send`, `makeAction`, ...) is meant to be called from that same thread.
* `ReceiveGate` callbacks (`Action::onReceive`) are the exception: they run on the network thread and must be short and thread-safe.
* `useWorkerThread = false` runs the engine inside `update()` instead, for single-threaded platforms and tests.

## Signaling strategies

A **strategy** is the kind of service peers use to find each other. Both sides of a room must use the same one. Nostr is the default and
needs no setup because there are public relays. Others are MQTT brokers, a self-hosted WebSocket relay, Supabase, WebTorrent trackers,
Firebase, or your own backend. [Signaling strategies](signaling.md) explains how to choose.

## What is not provided

Wiistero is a transport, not a game framework. It does not simulate your game, resolve conflicts, pick a host or run matchmaking:
those are the game's decisions. Media streams, `makeState`, roles and overlay routing from newer Trystero versions are not implemented
([compatibility](../reference/protocol/compatibility.md)).

## Next

[Actions and messaging](actions.md) · [Signaling strategies](signaling.md) · [Identity and security](security.md) ·
[Tuning](tuning.md)
