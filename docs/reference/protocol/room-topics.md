# Room topics

Source: `@trystero-p2p/core` `utils.mjs` (`topicPath`), `crypto.mjs` (`hashTopic`), `strategy.mjs`
(`topicFor`, `rootTopicP`, `selfTopicP`). Implementation: `src/protocol/trystero.cpp`.

```
topicPath(...parts)   = JSON.stringify(parts)                       // array of strings, no spaces
hashTopic(s)          = base64url( SHA-256( UTF-8(s) ) )            // 43 characters, no padding
rootPlain             = topicPath("Trystero", appId, roomId)        // ["Trystero","<appId>","<roomId>"]
rootTopic             = hashTopic(rootPlain)
peerTopic(peerId)     = hashTopic( topicPath(rootPlain, peerId) )   // note: rootPlain is nested as a JSON *string*
```

Details that matter:

* `JSON.stringify` escaping: `"` `\` and control characters (`\b \f \n \r \t`, others as `\u00xx`) are escaped;
  everything else, including non-ASCII and U+2028/9, is emitted as raw UTF-8. `src/utils/json.cpp` reproduces this.
* The password is **not** part of any topic. Peers with different passwords see each other's announcements and
  fail at decryption (`decrypt-failed`).
* A peer subscribes to `peerTopic(ownPeerId)` and `rootTopic`; it publishes announcements on `rootTopic` and
  signaling messages on the target's `peerTopic`.

Fixtures: `tests/fixtures/generated/trystero-0.27.0.json` → `topics[]`, checked by `topics_match_trystero`.
