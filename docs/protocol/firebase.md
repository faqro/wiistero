# Firebase strategy

Source: `@trystero-p2p/firebase` 0.27.0 (Firebase Realtime Database).
Implementation: `src/signaling/firebase/firebase.cpp`, HTTP layer in `src/signaling/http_client.*`. Enable with
`SignalingStrategy::Firebase` (`<wiistero/transports/firebase.hpp>`).

Trystero's package uses the Firebase JS SDK's private WebSocket protocol. Wiistero speaks the Realtime Database's public **REST + server-sent
events** API instead, which reads and writes the same data tree, so both kinds of client share rooms.

Configuration:

* `appId` = the database URL (`https://<db>.firebaseio.com`, or an emulator URL such as `http://127.0.0.1:9000?ns=demo`; a query string is
  preserved on every request).
* `RelayConfig::firebasePath` = root node, default `__trystero__` (Trystero's `rootPath`).
* `RelayConfig::firebaseAuth` = optional `auth` token appended to every request (Trystero takes a `firebaseApp` object; pass an ID token or
  database secret here instead). A `401/403` answer retires the relay (`relay-failed`).

Data layout under `<root>/<roomTopic>`:

* **Presence:** each peer `POST`s `{"_": "<announcement>"}`; entries live under the room node. The room node is watched with an SSE stream
  (`Accept: text/event-stream`); `put`/`patch` events are applied to a local JSON mirror and every new child is delivered as an announcement.
* **Signals:** a signal for peer P is `POST`ed to `<roomTopic>/<P's self topic>/<own peer id>`. Each peer watches its own signal node with
  a second SSE stream; each leaf is delivered once and then `DELETE`d.
* **Redirects** (`307`/`308`, used by Firebase to point to the right shard) are followed up to 3 times.
* **Cleanup.** When leaving, Wiistero deletes its presence entry and its inbox on a detached thread.

Differences to the SDK: the REST API has no `onDisconnect`, so if a Wiistero client crashes its presence entry stays until it is removed
(Trystero ignores stale entries because the peer never answers, so rooms still work; the node just accumulates a few entries).
Real-time rules must allow reads/writes under the root path.

Verified by `tests/interop/run-interop.mjs --strategy firebase --both-directions` against unmodified `@trystero-p2p/firebase` 0.27.0 peers
and the **Firebase Realtime Database emulator** (needs Java and `firebase-tools`; the runner reuses an emulator on
`WIISTERO_FIREBASE_EMULATOR`, default `127.0.0.1:9000`, or starts one). A real Firebase project has **not** been contacted by the automated
tests.
