# Identity and security

This page explains what Wiistero protects, what it does not, and which settings matter. The exact cryptography is specified in the
[protocol reference](../reference/protocol/overview.md).

## What you get by default

| Property | How |
| --- | --- |
| Signaling is unreadable to relays | SDP offers, answers and candidates are encrypted with AES-256-GCM under a key derived from the app ID, room ID and password |
| Every peer is authenticated | after the WebRTC connection is up, both sides run a handshake with ECDSA P-256 signatures that is **bound to the DTLS fingerprints** of the connection; a man in the middle fails it |
| An unverified peer is invisible | it never appears in `getPeers()`, never triggers `onPeerJoin`, and cannot deliver action messages |
| Sender IDs can be trusted | `PeerContext::peerId` and `userId` are derived from verified keys |
| Game data is encrypted in transit | WebRTC data channels run over DTLS |

What these do **not** give you: confidentiality from the *other players* (they see everything you send them), protection against a
*modified game client* sending bad data, or anonymity (see [Privacy](#privacy)).

## Identities

A **peer ID** (20 characters) identifies one connection endpoint and is new every session. A **user ID** (22 characters) identifies a
key pair that may persist. Both are derived from keys, so they cannot be spoofed.

By default the user identity is ephemeral: a new user ID on every run. To keep one between runs (so players can be recognized, saved
progress can be tied to them, or friends can be remembered), persist it:

```cpp
config.identityPath = "save/identity.key";   // created on first use, loaded afterwards
// or your own storage:
config.identityStorage.load = [](std::string& key) { /* read it */ return true; };
config.identityStorage.save = [](const std::string& key) { /* store it */ return true; };
```

Keep the file private: it is the player's private key, and whoever has it *is* that user. Use a path your platform can write to (the SD
card on a console, `Context.getFilesDir()` on Android, the app's Documents folder on iOS).

### Moving an identity between Wiistero and a browser

The key is stored in Trystero's `trystero_uk_...` format, so it can move in both directions:

```cpp
std::string key = client.exportIdentity();   // after initialize(); give it to the user to import in a browser's importUserIdentity()
config.identityKey = "trystero_uk_...";      // import a key exported by Trystero's exportUserIdentity()
```

## Room passwords

```cpp
config.password = "room secret";   // optional; interoperates with Trystero's `password` option
```

A password is mixed into the signaling key with PBKDF2 (600 000 iterations), so players who do not know it cannot read the signaling
messages and cannot join. Remember:

* **It costs CPU time.** The 600 000 iterations are Trystero's protocol constant and cannot be lowered without breaking compatibility.
  A desktop takes a fraction of a second; a Wii or 3DS needs on the order of tens of seconds. The library derives the key off the game
  thread, so the game keeps running, but the join is delayed. Avoid passwords for casual play on constrained platforms.
* **It is a shared secret.** Anyone you give it to can join. It is not an access-control system for competitive integrity.
* All peers must use exactly the same password.

## TLS

Signaling connects to `wss://` relays and verifies their certificates by default (`config.tls.verifyPeer = true`).

* **Platforms with a trust store** use it automatically: the Windows root store, `/etc/ssl` on Linux, the system anchors on macOS, the
  system CA directory on Android.
* **Platforms without one** need a CA bundle: all Nintendo consoles. iOS embeds one at build time, and UWP falls back to an embedded one if
  the AppContainer cannot read the system store. Ship Mozilla's `cacert.pem` and pass its contents:

  ```cpp
  config.tls.caBundlePem = readFile("sd:/mygame/cacert.pem");
  ```

* **A wrong console clock breaks certificate checks.** See [Wii](../platforms/wii.md#clock) and the [clock](../reference/api.md#clock) API.
* `config.tls.verifyPeer = false` turns verification off for debugging. Do not ship it: a network attacker could then impersonate a relay
  (they still cannot read the encrypted SDP or pass the peer handshake, but they can disrupt or mislead discovery).

## Privacy

WebRTC connects peers directly, so **each peer learns the other peers' IP addresses** (including local addresses, in the candidates).
That is inherent to peer-to-peer. If it matters to your players:

```cpp
config.ice.relayOnly = true;                       // only use TURN: peers see your TURN server's address, not yours
config.ice.additionalServers.push_back(turn);      // you need a TURN server for that
```

TURN credentials belong in configuration or a service that issues short-lived credentials, never in the source of a shipped game.

STUN servers (Google and Cloudflare by default) see that you are connecting. Set `config.ice.useDefaultServers = false` and list your own
servers if that is a problem.

## Randomness

Every key, nonce and ICE credential comes from one CSPRNG. Desktop and mobile platforms seed it from the operating system. The Wii and
Wii U have no documented hardware random source, so the platform seeds it from timing jitter; **feed it more** from your game, which is
cheap:

```cpp
wiistero::addEntropy(data, length);   // controller input timing, frame times, ...; call before initialize() and now and then
```

## Hardening your game

* Treat every message as untrusted input: check its kind, clamp numbers, cap lengths and ignore unknown fields.
* Set `limits` to what your game needs (`maxPeers`, `maxMessageBytes`, `maxReceiveBytes`) so that one peer cannot make you allocate
  without bound ([Tuning](tuning.md)).
* Use `Action::onReceive` gates to refuse transfers that are too large or from unexpected peers.
* Do not make the peer ID or user ID secret: they are visible to everyone in the room.
* A cheating-resistant game needs an authority the cheaters do not control. Peer-to-peer rooms alone cannot provide that.

## Next

[Tuning](tuning.md) · [Troubleshooting](troubleshooting.md) · [Handshake and identity protocol](../reference/protocol/handshake.md)
