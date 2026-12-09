# Action frames (wire version 3)

Source: `action-wire.mjs`, `actions.mjs`, `data-limits.mjs`. Implementation: `src/protocol/action_wire.cpp`.
Fixtures: `frames[]` (frames emitted by the real Trystero wire manager). Wiistero's encoder is checked for
**byte-identical output** and its decoder for correct delivery.

All integers are big-endian. `type` is the action name, UTF-8, 1-32 bytes, zero padded; names starting with `@_` are
internal (`@_hsdata`, `@_hsready`, `@_leave`, `@_ping`, `@_response`, …) and rejected from user code.

```
byte 0        version = 3
byte 1        bits 0-3 kind, bits 4-5 payload format, bit 6 "wide chunks" (offer only)
kind          0 inline · 1 offer · 2 chunk · 3 accepted · 4 rejected · 5 cancelled
format        0 text (UTF-8) · 1 JSON (UTF-8 JSON.stringify) · 2 binary

inline  (kind 0, ≤ 16 384 bytes total)
  [0]=3 [1]=0|fmt<<4 [2..33]=type [34..35]=metaLen(u16) [36..]=metadata JSON, then payload

offer   (kind 1; used when 36 + metaLen + size > 16 384)
  [0]=3 [1]=1|fmt<<4|wide<<6 [2..33]=type [34..35]=metaLen [36..39]=transferId(u32) [40..47]=size(f64) [48..]=metadata JSON

accepted/cancelled  [0]=3 [1]=kind [2..5]=transferId
rejected            [0]=3 [1]=4    [2..5]=transferId [6..]=reason UTF-8 (≤ 200 bytes)
chunk   (kind 2)    [0]=3 [1]=2    [2..5]=transferId [6..13]=offset(f64) [14..]=data
```

* Transfer IDs are a counter per sender, starting at 0. Chunks are `16 384 - 14` bytes, or `65 536 - 14` when the
  offer carries the wide flag. Offsets must be multiples of the chunk size, each chunk exactly once.
* A receiver **accepts** an offer when a listener exists, no other transfer from that peer is active and the bytes
  fit its budget; otherwise it waits or **rejects** (size limit, receive gate refused, unregistered action).
  Senders time out after 120 s without a reply; idle receive transfers expire after 120 s.
* Metadata is any JSON value (≤ 16 336 bytes), delivered to the receiver as `ctx.metadata`.
* Messages received before a listener exists are buffered (32 per peer and action, 10 s).
* Invalid frames, wrong version, bad formats, oversize inline frames or malformed payload JSON disconnect the peer.

## Request / response

`makeAction(name, {kind:"request"})` sends the request as an ordinary action message whose metadata is
`{"r":"<uuid>","m":<user metadata>}`. The reply is an `@_response` message with metadata `{"r":"<uuid>"}` and the
response payload, or metadata `{"r":…, "e":"<error ≤ 512 chars>"}` with a JSON `null` payload. `room.ping()` is the
request action `@_ping` with an empty text payload and an empty text response.
