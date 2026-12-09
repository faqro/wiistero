# Identity

Source: `identity.mjs`, `crypto.mjs`. Implementation: `src/protocol/trystero.cpp`, `src/protocol/identity.cpp`,
`src/protocol/handshake.cpp`.

Two independent ECDSA P-256 key pairs are involved:

| Key | Lifetime | Derives | Used for |
| --- | --- | --- | --- |
| **endpoint key** | one per process/session (ephemeral) | `peerId` (20 chars) | signs the handshake; identifies one connection endpoint |
| **user key** | ephemeral or persistent | `userId` (22 chars) | signs the handshake; identifies the *person/console* across sessions and peers |

```
compactPub = base64url(x) + "." + base64url(y)            // 87 chars, 32-byte big-endian coordinates
peerId     = base62( SHA-256("trystero:pid:v1:" + compactPub), 20 )
userId     = base62( SHA-256("trystero:uid:v1:" + compactPub), 22 )
base62(bytes, n) = the n least-significant base-62 digits of the 256-bit big-endian integer,
                   most significant first, alphabet 0-9A-Za-z
```

Signatures are 64-byte IEEE P1363 (`r || s`) ECDSA-SHA256 with **low-S** (`s ≤ n/2`); high-S signatures are
rejected. Several peers (endpoints) may share one user ID, e.g. two browser tabs; `onUserJoin`/`onUserLeave` fire
for the first/last peer of a user, `onPeerJoin`/`onPeerLeave` for every peer.

## Persistence and import/export

`trystero_uk_` + base64url(`{"d":…,"x":…,"y":…}`) (JWK scalars, base64url, in this key order) is Trystero's
`exportUserIdentity()` format. `UserIdentity::import()` accepts it (or a P-256 private JWK) and `exportKey()`
produces it, so a key can move between a browser and a Wii. Persist it with `WiisteroConfig::identityPath`
(e.g. `sd:/game/identity.key`) or `identityStorage` hooks. Without either the user identity is ephemeral.

The Nostr signing key is generated separately per room and has nothing to do with these keys.

Fixtures: `identity` (key, IDs, export string, a Trystero signature) → `identity_matches_trystero`.
