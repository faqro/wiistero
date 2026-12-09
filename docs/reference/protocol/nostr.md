# Nostr strategy

Source: `@trystero-p2p/nostr` `index.mjs`, `protocol.mjs`. Implementation: `src/signaling/nostr/nostr.cpp`,
`src/crypto/crypto.cpp` (BIP-340).

* **Relays.** 30 default URLs (`defaultNostrRelays()`, copied verbatim). With no `relayConfig.urls`, the list is
  shuffled with Trystero's seeded shuffle (seed = `hash32(appId)`) and the first `redundancy` (default **5**) are
  used, so a Wiistero peer and a Trystero peer pick the **same relays** for the same `appId`.
  Fixture: `relaySelection[]`.
* **Event kind.** `20000 + (FNV-1a(topic) mod 10000)` (ephemeral range). FNV-1a is over UTF-16 code units
  (topics are ASCII).
* **Event.** `tags = [["x", topic]]`, `content` = the payload string, `created_at` = unix seconds,
  `pubkey` = x-only secp256k1 key.
  `id = hex(SHA-256(JSON.stringify([0, pubkey, created_at, kind, tags, content])))`,
  `sig = hex(BIP-340 Schnorr(id))`. One random signing key per joined room (not related to the identity keys).
* **Subscription.** `["REQ", genId(64), {"kinds":[…unique kinds…], "since": now-60, "#x":[rootTopic, selfTopic]}]`
  (one REQ per ≤250 topics). Messages are delivered by matching the `x` tag.
* **Relay handling.** `OK false` with `blocked|restricted|auth-required|pow:` retires the relay;
  `rate-limited:` starts a cool-down (60 s, doubling to 15 min); `CLOSED` re-subscribes after 5.3 s (doubling to
  60 s). Announcements are replayed after reconnects.
* **Reconnect.** Exponential back-off starting at 3.3 s (max 60 s), subscriptions restored.

Verification: the local test relay (`tests/interop/local-relays.mjs`) verifies every event id and signature with
`@noble/secp256k1`; a Wiistero peer that signed incorrectly would be rejected (`relay.stats.badEvents`).
