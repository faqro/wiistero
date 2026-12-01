# Authenticated handshake

Source: `handshake.mjs`, `room.mjs`. Implementation: `src/protocol/handshake.cpp`, `src/core/room_core_peers.cpp`.

Run over the data channel as JSON messages in the internal `@_hsdata` action, **before** a peer becomes visible.
The *initiator* is the peer with the lower peer ID (the same side that created the offer).

```
local/remote DTLS = sorted, de-duplicated, lower-cased  a=fingerprint:<value>  lines of the local/remote SDP

step 1 (I→R)  {"__trystero_id":1, "n":<uuid>, "dtls":[I fp], "uid", "pk":<I endpoint compactPub>, "uk":<I user compactPub>}
step 2 (R→I)  {"__trystero_id":2, "n":<uuid>, "dtls":[R fp], "uid", "pk", "uk", "ps":<sig>, "us":<sig>}
step 3 (I→R)  {"__trystero_id":3, "ps":<sig>, "us":<sig>}

transcript = UTF-8 JSON.stringify([ "trystero:id-hs:v2", appId, roomId, initPeerId, respPeerId,
                                     initNonce, respNonce, initDtls[], respDtls[], initUid, respUid ])
ps = ECDSA(endpoint key, transcript)    us = ECDSA(user key, transcript)       // base64url, 64 bytes each
```

Verification of each claim message: `n` ≥ 16 chars; `dtls` equals the fingerprints seen in the SDP (anything else is
a MITM → failure); `peerId(pk) == the peer ID we connected to`; `userId(uk) == uid`; both signatures verify over the
transcript. Failure → `handshake-failed` error and the peer is dropped. A 10 s timeout applies.

## Readiness

After a successful local handshake each side sends `@_hsready` (empty text payload) and activates the peer when it has
*received* the other side's ready too. With `maxUsers` set the responder waits for the initiator's ready first and
may answer `{"ok":false,"err":"room full"}` instead (Wiistero raises `room-full` when it receives that).
Unauthenticated peers never appear in `getPeers()` and cannot deliver actions (only `@_hsdata`, `@_hsready` and
`@_leave` are accepted while pending).

`@_leave` (empty text) is sent to all peers when leaving.
