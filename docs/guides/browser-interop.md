# Browser interoperability

A Wiistero game and a web page that uses [Trystero](https://github.com/dmotz/trystero) 0.27.0 can share a room. This is useful for a web
companion or a web version of a native game, for cross-play between a browser and a console, and for testing your game without a second
device.

## Matching rules

A browser peer and a Wiistero peer meet if all of these match:

| Setting | Wiistero | Trystero (JavaScript) |
| --- | --- | --- |
| app ID | `config.appId` | `joinRoom({ appId })` |
| room ID | `client.joinRoom("room")` | `joinRoom(config, "room")` |
| strategy | `config.strategy` | the package you import (see below) |
| password | `config.password` | `joinRoom({ password })` |
| action names | `room->makeAction("chat")` | `room.makeAction('chat')` |

| Wiistero `SignalingStrategy` | Trystero package |
| --- | --- |
| `Nostr` | `trystero` (the default) or `@trystero-p2p/nostr` |
| `MQTT` | `@trystero-p2p/mqtt` |
| `WsRelay` | `@trystero-p2p/ws-relay` |
| `Supabase` | `@trystero-p2p/supabase` |
| `Torrent` | `@trystero-p2p/torrent` |
| `Firebase` | `@trystero-p2p/firebase` |

The browser side must use version **0.27.0** of these packages: other versions may speak a different protocol.

## Try it

1. Run the console chat: `basic_room --app wiistero-demo --room demo` (see [Examples](../getting-started/examples.md)).
2. Open [`examples/browser-interoperability/index.html`](../../examples/browser-interoperability/index.html) in a browser. It loads Trystero 0.27.0
   from a CDN; leave the app ID `wiistero-demo` and room `demo`, choose the same strategy and click *Join*.
3. Type in either side: the other prints the message.

The page's essential part is just:

```js
import { joinRoom } from 'https://esm.sh/trystero@0.27.0'

const room = joinRoom({ appId: 'wiistero-demo', trickleIce: false }, 'demo')
const chat = room.makeAction('chat')

room.onPeerJoin(peer => console.log('joined', peer.peerId))
chat.onMessage((data, ctx) => console.log(ctx.peerId, data))
chat.send('hello from the browser')
```

## Payloads across the two sides

Wiistero's three payload kinds map to what Trystero sends: a JavaScript string is a **text** payload, a plain object, array or number a **JSON**
payload, and an `ArrayBuffer` or typed array a **binary** payload. Metadata that a sender attaches arrives on the other side in the handler's
context (`PeerContext::metadata` in Wiistero, `ctx.metadata` in Trystero).

Large messages are chunked identically on both sides. Wiistero rejects a payload above `limits.maxMessageBytes` (1 MiB by default); a
browser game that sends bigger messages to a console must keep them below the console's limit.

## Things to know

* **Identity.** User identities import and export in Trystero's format, so one player can keep the same user ID in the browser and on a
  console ([Identity and security](security.md#moving-an-identity-between-wiistero-and-a-browser)).
* **DTLS role.** Wiistero offers with `a=setup:active` by default so that it is always the DTLS client, which avoids a failure with Chrome's
  fragmented ClientHello. Other browsers are untested; set `config.ice.dtlsRole = DtlsRole::Standard` if one rejects it.
* **mDNS candidates.** Browsers hide local IPs behind `.local` names, and Wiistero does not resolve them. Two machines on the same LAN may
  therefore connect through server-reflexive candidates only, which works if the router supports hairpinning. Testing a browser and a
  console on one LAN can fail for that reason; test from two networks or with a TURN server.
* **Not implemented:** Trystero's media streams, `makeState`/`makeUserState`, roles and overlay routing. A browser peer that uses them still
  connects, but Wiistero ignores those frames ([compatibility](../reference/protocol/compatibility.md)).
* **Browser-only games.** Wiistero is native-only. A browser version of a game uses Trystero itself.

## Next

[Signaling strategies](signaling.md) · [Troubleshooting](troubleshooting.md) · [Protocol overview](../reference/protocol/overview.md)
