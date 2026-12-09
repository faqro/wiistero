# Signaling encryption

Source: `crypto.mjs` (`genKey`, `derivePasswordRoomKeys`, `encrypt`, `decrypt`), `signal-handler.mjs`
(`buildSignalAad`). Implementation: `src/protocol/trystero.cpp`, `src/crypto/crypto.cpp`.

## Room key (AES-256-GCM)

```
no password:   key = SHA-256( JSON.stringify(["trystero:room-aes:v3", appId, roomId]) )

password:      salt   = SHA-256( JSON.stringify(["trystero:pbkdf2-master:v3", appId, roomId]) )
               master = PBKDF2-HMAC-SHA256(UTF-8(password), salt, 600000 iterations, 32 bytes)
               key    = HKDF-SHA256(ikm = master, salt = 32 zero bytes, info = "trystero:room-aes:v3", 32 bytes)
```

600 000 PBKDF2 iterations take roughly 10-15 s on a Wii's PowerPC. Wiistero derives the key on the networking
thread, so the game keeps running; announcing starts when it is done.

## Ciphertext

```
plaintext   = UTF-8 SDP string (offers/answers) or JSON-encoded RTCIceCandidateInit (candidates)
iv          = 12 random bytes
aad         = UTF-8( type + "|" + senderPeerId + "|" + offerId )      type ∈ offer | answer | candidate
ciphertext  = AES-256-GCM(key, iv, aad, plaintext)                    // includes the 16-byte tag at the end
wire        = base64url( iv || ciphertext )                           // no padding, ≥ 28 bytes decoded
```

The decoder must reject non-canonical base64url (decode → re-encode must reproduce the input); `util::fromBase64Url`
does. `senderPeerId` is the peer that *created* the message (taken from the `peerId` field).

## Message shapes (JSON strings published to the target's peer topic)

```json
{"peerId":"<sender>","offerId":"<id>","offer":"<ciphertext>"}
{"peerId":"<sender>","offerId":"<id>","answer":"<ciphertext>"}
{"peerId":"<sender>","offerId":"<id>","candidate":"<ciphertext>"}
```

Fixtures: `encryption[]` (ciphertexts produced by Trystero, with and without a password) decrypt in
`signal_decrypt_matches_trystero`.
