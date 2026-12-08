# Supabase strategy

Source: `@trystero-p2p/supabase` 0.27.0 (`supabase-js` Realtime broadcast channels).
Implementation: `src/signaling/supabase/supabase.cpp`. Enable with `SignalingStrategy::Supabase` (`<wiistero/transports/supabase.hpp>`).

Configuration, exactly like Trystero's `joinRoom({appId, supabaseKey}, ...)`:

* `appId` = the Supabase project URL (`https://<ref>.supabase.co`).
* `RelayConfig::supabaseKey` = the anon public key.

Both are required; `relay-failed` is reported otherwise.

* **Transport.** One WebSocket to `wss://<project>/realtime/v1/websocket?apikey=<key>&vsn=1.0.0` (a `ws://` URL stays `ws://`).
  Wiistero speaks the Phoenix **1.0.0 JSON serializer** (objects, not the arrays of 2.0.0); the Realtime server bridges both versions.
* **Topics.** One channel per Trystero topic: `realtime:room:<topic>:messages`. Wiistero joins the self topic and the room topic
  (`phx_join` with `config.broadcast {ack:false, self:false}`), and leaves a channel that has been idle for 30 s.
* **Messages.** Broadcast events (`event:"broadcast"`, `payload:{type:"broadcast", event:E, payload:P}`):
  `E = "join"` carries a presence announcement as a JSON object, `E = "sdp"` carries a signaling string.
* **Keepalive.** A `heartbeat` on the `phoenix` topic every 25 s. A refused join (`phx_reply` status other than `ok`, for example a wrong
  key) retires the relay and counts towards `relay-failed`.
* **Reconnects** replay the channel joins and the last announcements, as for every strategy.

Verified by `tests/interop/run-interop.mjs --strategy supabase --both-directions` against unmodified `@trystero-p2p/supabase` 0.27.0 peers
and a local Phoenix mock that accepts both serializers and supabase-js's binary broadcast frames, and requires the `apikey`, a join before a
broadcast, and the `config.broadcast` block. A real Supabase project has **not** been contacted by the automated tests.
