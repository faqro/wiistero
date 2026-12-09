# Tuning for performance and memory

Wiistero is built to run on a Wii, so its defaults are conservative and everything that costs memory is bounded. This page explains the
settings that matter and the costs you should know about when you design your game's networking.

## Resource limits

`config.limits` (`ResourceLimits`) caps what remote peers can make the library allocate. These are Wiistero limits, not protocol constants,
so tune them per game and per platform:

| Field | Default | What it bounds | Advice |
| --- | --- | --- | --- |
| `maxPeers` | 8 | simultaneous remote peers (connected or handshaking); more are dropped | set it to your game's player count minus one. Every peer costs memory and CPU (a WebRTC stack per connection) |
| `maxQueuedMessages` | 4096 | messages waiting for the next `update()`; beyond it messages are dropped and `message-queue-full` is reported | size it for (message rate × time between updates). Lower it on small devices |
| `maxMessageBytes` | 1 MiB | the largest payload sent or accepted | set it to the largest message your game really sends. Consoles: 256 to 512 KiB |
| `maxPendingConnections` | 64 | half-open WebRTC negotiations | lower it on constrained platforms |
| `maxBufferedBytesPerPeer` | 512 KiB | per-peer send buffer high-water mark; senders pause above it (backpressure) | lower it to bound memory when sending big payloads |
| `maxReceiveBytes` | 4 MiB | total bytes reserved for in-flight chunked receives across all peers | lower it on small devices |

The hardware test apps run the Wii with `maxPeers = 4`, `maxMessageBytes = 512 KiB` and `maxReceiveBytes = 2 MiB`.

## The update loop

* Call `client.update()` **at least once per frame**. The worker thread keeps running independently, so a slow `update()` never stalls the
  connection, but it delays your callbacks and fills the message queue.
* Keep your handlers cheap. All of them run inside `update()`, so a slow handler delays the next frame.
* Run on a single thread? Set `config.useWorkerThread = false` and the engine runs inside `update()` (blocking DNS and TCP connects still use
  short-lived helper threads).
* Call `room->leave()` and `client.shutdown()` when you are done, and call `update()` once after `leave()` if you run without the worker
  thread, so the room's memory is released.

## Sending efficiently

* **Send state at a fixed rate**, not once per frame: 10 to 30 messages per second per peer is plenty for most games, with interpolation on
  the receiving side. Every message has a few dozen bytes of overhead.
* **Send deltas, not snapshots,** when state is large and mostly unchanged.
* **Prefer binary or compact JSON for hot paths.** Long key names in JSON are paid for on every message; a small packed binary payload is
  cheaper to encode, send and parse.
* **Chunked transfers** (payloads above about 16 KiB) are for occasional big data (maps, saves), not for streaming. Only one is active per
  peer at a time.
* **Targeted messages** (`sendTo`) cost less than broadcasts in rooms with several peers.

## Costs to plan for

| Cost | Where | What to do |
| --- | --- | --- |
| **Room password** (PBKDF2, 600 000 iterations) | about 0.3 s on a desktop; tens of seconds on a Wii or 3DS | derived off the game thread, so the game stays responsive, but joining is delayed. Skip passwords for casual play on consoles |
| **Joining** (relay connections, ICE, DTLS, SCTP, handshake) | seconds | show a "connecting" state; do not block on it |
| **Memory per room and peer** | hundreds of KiB to megabytes, mostly TLS buffers, the CA bundle and thread stacks | see the platform pages for measured figures; lower the `limits` |
| **Thread stacks** | 256 to 512 KiB per thread on the consoles | the platform modules set these; they are tunable per platform |
| **CA bundle** (about 200 KB, 100+ certificates) | each relay connection holds a copy on consoles | prefer fewer relays; use a smaller bundle if you only need the relays you use |
| **Clock correction** | one HTTP `Date` header per relay | free |

On a Nintendo 3DS an application has roughly 64 MiB for the whole game on an Old 3DS; see [3DS](../platforms/3ds.md#memory) before you size your
limits.

## Signaling-only builds

If a platform cannot run WebRTC, or you only need signaling for tests, build with `-DWIISTERO_BUILD_WEBRTC=OFF`. That removes libdatachannel
and its dependencies; rooms can then discover peers but not connect to them.

## Measuring

The core ships microbenchmarks in [`tests/bench/bench.cpp`](../../tests/bench/bench.cpp):

```sh
cmake --preset bench && cmake --build --preset bench
build/bench/tests/bench/wiistero_bench
```

On a console, the hardware test app's `--bench` mode prints PBKDF2, ECDSA, SHA-256, AES-GCM and heap figures from the real device
([Testing a platform](../platform-development/testing.md)). Measure on the target hardware before you decide limits: a desktop's numbers do
not carry over.

## Next

[Platform pages](../platforms/README.md) · [Configuration reference](../reference/configuration.md) · [Troubleshooting](troubleshooting.md)
