# Announcements and peer discovery

Source: `strategy.mjs` (announce loop), `signal-handler.mjs`, `topic-strategy.mjs`. Implementation:
`src/core/room_core_signal.cpp`.

## Announcement message

Published to `rootTopic`:

```json
{"peerId":"<20 base62 chars>"}
```

The Nostr strategy adds `"nonce": genId(8)` (8 base62 chars) to every publish so relays do not deduplicate it.

## Timing

Per relay: first announce as soon as the subscription is established, then after 233, 533, 1333, 5333 ms, then
every 60 000 ms. A disconnect of any peer, or a relay reconnect, restarts the warm-up sequence.

## Who offers

For an announcement from peer `P` seen by `S`:

* `S.id < P.id`  → `S` creates an offer for `P` (it is the *offerer*).
* `S.id >= P.id` → `S` sends `{"peerId": S.id}` directly to `P`'s peer topic (rate-limited to 1/s/relay) so that `P`
  treats it like an announcement and offers.

## Retries, expiry and limits (all reproduced)

| Constant | Value |
| --- | --- |
| offer re-send | after 2 s, then every 4.8 s, 2 retries (3 sends) |
| offer lifetime | 57.333 s; 23.333 s after an answer arrived |
| answering lifetime | 23.333 s |
| stale connected peer grace | 7.533 s |
| max signal message | 131 072 chars; SDP ≤ 65 536; candidate ≤ 4 096 |
| tracked peers / pending connections | 256 / 64 (`limits.maxPendingConnections`) |
| peer ID | `^[0-9A-Za-z]{20}$`; offer ID `^[\w.~:!-]{1,64}$` |

`peer-connect-failed` is raised when SDP was exchanged but the connection did not come up before expiry.
`relay-failed` is raised when every relay failed to connect.
