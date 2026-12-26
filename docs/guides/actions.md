# Actions and messaging

An **action** is a named message channel in a room, the equivalent of `room.makeAction(name)` in Trystero. This page covers everything you
can do with one. The exact signatures are in the [API reference](../reference/api.md#action).

```cpp
Action chat = room->makeAction("chat");
chat.onMessage([](const Payload& data, const PeerContext& ctx) { /* ... */ });
chat.send("hello");
```

* Names are 1 to 32 UTF-8 bytes. Names that start with `@_` are reserved for the protocol.
* `Action` handles are cheap to copy. A default-constructed `Action` is invalid (`valid()` is false).
* Create actions right after joining. Messages that arrive before you register `onMessage` are buffered for a short time (32 per peer and
  action, 10 seconds), so a small delay does not lose anything, but do not rely on it for late registration.

## Payloads

`Payload` is one of three kinds. Build one with `fromText`, `fromJson` or `fromBinary`, or let `send` convert for you:

```cpp
chat.send("text");                                   // Text
Json j = Json::object(); j.set("hp", 10);
chat.send(j);                                        // JSON
chat.send(Payload::fromBinary(bytes));               // Binary (std::vector<uint8_t>)
chat.send(buffer, length);                           // Binary from a pointer and a length
```

On the receiving side, check the kind before you use a field:

```cpp
action.onMessage([](const Payload& p, const PeerContext& ctx) {
    if (p.isText())        { /* p.text */ }
    else if (p.isJson())   { /* p.json */ }
    else if (p.isBinary()) { /* p.bytes */ }
});
```

The sender chooses the kind, so a message may not be the kind you expect. Never assume; this is the first line of defence against
malformed or hostile peers. [`Json`](../reference/api.md#json) is a small value type whose `dump()` matches `JSON.stringify`; `get(key)`
returns a shared null for missing keys, so chained access never fails.

`onBytes` is a raw alternative to `onMessage`: it gives `(peerId, data, length)` with the payload's bytes as sent (UTF-8 for text,
serialized JSON for JSON).

## Sending

| Call | Goes to |
| --- | --- |
| `send(data)` | every connected, authenticated peer |
| `send(data, options)` with `options.targets = {id1, id2}` | only those peers |
| `sendTo(peerId, data)` | one peer |

All of them return `false` if the action is invalid or the room was left; **delivery** results come through `SendOptions::onComplete`.

```cpp
SendOptions options;
options.metadata = Json("level1.map");                    // delivered to the receiver as ctx.metadata, <= ~16 KB
options.onProgress = [](double p, const PeerContext& ctx) { /* 0..1 per peer */ };
options.onComplete = [](const Status& status) { /* ok, or why it failed */ };
options.cancel = token;                                    // a CancelToken; token.cancel() aborts the transfer
action.send(payload, options);
```

`Status` has `ok`, `kind` (`Aborted`, `Disconnected`, `Timeout`, `Rejected`, `Failed`) and a `message`. It converts to `bool`.

Messages are delivered **reliably and in order** per peer (SCTP data channels with ordered delivery). There is no unreliable or
unordered mode.

## Receiving

* `onMessage(handler)`: called from `update()` with the payload and a `PeerContext` (`peerId`, `userId`, `metadata`). It returns an
  `Unsubscribe` function.
* `onReceiveProgress(handler)`: progress of a large incoming transfer.
* `onReceive(gate)`: a **gate** that runs before a transfer is accepted and can refuse it by returning `false` (for example by size,
  using `ReceiveContext::byteLength`, or by sender). The gate runs on the network thread, so keep it short and thread-safe.

```cpp
file.onReceive([](const ReceiveContext& ctx) { return ctx.byteLength <= 256 * 1024; });
```

* `setPayloadFilter(filter)`: sees each received payload's bytes before they are decoded and drops it by returning `false`. Slow
  devices use it to skip stale or irrelevant JSON without parsing it. Like the gate, it runs on the network thread.

```cpp
state.setPayloadFilter([](const std::string&, const uint8_t*, size_t length) { return length < 4096; });
```

## Large payloads

You do not need to chunk anything yourself. A payload that fits one data-channel message (about 16 KiB) is sent as is; a larger one is
offered to the receiver, which accepts it, and the data is then sent in chunks with backpressure and reassembled before `onMessage`
fires. Rules:

* The largest payload sent or accepted is `limits.maxMessageBytes` (default 1 MiB; Trystero's own default of 256 MiB is far too much for a
  console). A send above it completes with a `Failed` status; an incoming transfer above it is rejected.
* The memory reserved for incoming transfers across all peers is `limits.maxReceiveBytes`. An offer that does not fit waits or is rejected.
* Only one chunked transfer from a given peer is active at a time; the wire format is in
  [Action frames](../reference/protocol/action-frames.md).
* A sender that gets no reply gives up after 120 seconds; an idle receive transfer expires after 120 seconds.

## Requests and responses

A **request action** gives a question-and-answer channel (Trystero's `makeAction(name, {kind: 'request'})`).

```cpp
// Answerer
RequestAction score = room->makeRequestAction("get-score");
score.onRequest([&](const Payload& question, const PeerContext& ctx) -> std::optional<Payload> {
    return Payload::fromJson(Json(myScore));              // the response; return std::nullopt to answer with an error
});

// Asker
RequestOptions options;
options.target = peerId;                                  // required: who to ask
options.timeoutMs = 5000;                                 // 0 means no timeout
score.request(Payload::fromText("please"), options, [](const RequestResult& result) {
    if (result.status) { /* result.payload */ }
    else               { /* result.status.kind / message: Timeout, Rejected, Failed, ... */ }
});
```

The result callback runs inside `update()`. `RequestAction::onReceive` is the same gate as for plain actions. `Room::ping(peerId, callback)`
is a request under the hood and gives you the round-trip time in milliseconds.

## Patterns

* **Each player owns its own state** and broadcasts it; others only read it. This avoids most conflicts.
* **Late joiners:** when `onPeerJoin` fires, `sendTo` the newcomer your current state ([tutorial](../getting-started/first-game.md#4-track-who-is-in-the-room-and-help-late-joiners)).
* **Rate:** send continuous state at a fixed rate and interpolate, instead of once per frame ([Tuning](tuning.md)).
* **Validate everything.** Messages come from other people's machines. Check the kind, clamp numbers, cap sizes and ignore unknown fields.
* **Version your messages.** Put a version number in your JSON (or your first byte) so an old client and a new client can tell each other's
  formats apart.

## Next

[Signaling strategies](signaling.md) · [Identity and security](security.md) · [API reference](../reference/api.md)
