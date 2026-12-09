# Troubleshooting

## First steps

1. **Turn on logging.** The library logs to stderr at `Warn` and above by default.

   ```cpp
   setLogLevel(LogLevel::Debug);
   setLogHandler([](LogLevel level, const std::string& message) { std::fprintf(stderr, "[wiistero] %s\n", message.c_str()); });
   ```

   On a console, route the handler to your on-screen console or a log file on the SD card. For connection problems set
   `config.ice.verboseLogging = true` to include libdatachannel's ICE, DTLS and SCTP diagnostics (very chatty).

2. **Listen to the events.** `room->onError`, `room->onRelayState` and `room->onConnectionState` tell you which stage fails: relays
   connect first, then peers negotiate.

3. **Check that both sides match:** same `appId`, room ID, strategy and password, and Wiistero/Trystero 0.27.0.

## Peers never appear

| Symptom | Likely cause and fix |
| --- | --- |
| `relay-failed` ("all signaling relays failed") | no relay was reachable: the network blocks the relays, DNS fails, or on a console the clock or CA bundle is wrong (below). Try another strategy or your own relay ([Signaling](signaling.md)) |
| `relay-failed` right after joining, naming a missing setting | the strategy needs configuration: `relay.urls` for `WsRelay`, `relay.supabaseKey` for Supabase, `relay.customFactory` for Custom |
| relays connect, but nobody joins | different `appId`, room, strategy or password. Nostr and MQTT rooms never see each other |
| peers join each other on one machine but not across networks | restrictive NAT or firewall blocking UDP. Add a TURN server (`config.ice.additionalServers`), or test from another network |
| `peer-connect-failed` (the message mentions TURN) | the two devices cannot reach each other over UDP: AP isolation or a VPN. Use the same network, or TURN |
| a browser and a console on the same LAN do not connect | browsers hide local addresses behind mDNS names that Wiistero cannot resolve; test from two networks, or use TURN ([Browser interop](browser-interop.md#things-to-know)) |
| only some joins hang, with a browser peer | DTLS role. Make sure `ice.dtlsRole` is the default (`Client`); try `Standard` only if a browser rejects the offers |
| the peer is visible on the relay but `handshake-failed` | mismatched passwords, or a modified peer |
| `room-full` | the room has reached its `maxUsers` |

## Certificates and the clock (consoles)

| Symptom | Cause and fix |
| --- | --- |
| `wss://` relays fail on a console | no CA bundle: provide `tls.caBundlePem` (Mozilla's `cacert.pem`) |
| they still fail with a bundle | the console clock is far off, so certificates look expired or not yet valid. Set the date and time |
| Nostr relays connect but no peer joins | Nostr events are timestamped and peers subscribe with `since: now`. Consoles store *local* time, so Wiistero learns the correction from the relays' HTTP `Date` header (`clock.syncFromRelays`, on by default). A relay without that header needs `clock.offsetSeconds` |

## Messages are lost or late

| Symptom | Cause and fix |
| --- | --- |
| `message-queue-full` | `update()` is called too rarely, or the queue is small. Call it every frame or raise `limits.maxQueuedMessages` |
| a transfer is `Rejected` or fails with `payload exceeds limits.maxMessageBytes` | the payload is over a limit on the sender or the receiver. Raise `limits.maxMessageBytes` on both, or send less |
| messages do not arrive at all | the receiver has not created the action (create actions right after joining), or the peer was dropped at `maxPeers` |
| handlers run late | a slow handler or a slow game loop delays `update()` |
| a peer disappears after a few seconds of silence | a connection that stays `disconnected` for 5 seconds is closed. Phones and laptops that sleep drop out; rejoin when the app returns |

## Build and link problems

| Symptom | Cause and fix |
| --- | --- |
| `wiistero_use_prebuilt: could not download ...` | that target is not published at that tag. Check the release page and the tag spelling |
| undefined references to libogc, ctru or wut symbols | link with the pack's `wiistero::wiistero` target, which carries them; with plain Makefiles use `wiistero.mk` |
| a console build links but misbehaves at run time (hangs, crashes in threads) | the `--wrap` link options are missing, which is **not** a link error: use `wiistero::wiistero` or `WIISTERO_LDFLAGS` ([3DS](../platforms/3ds.md#plain-devkitarm-makefile)) |
| `thread_local` fails to link on the Wii U | the Wii U toolchain does not support it; remove it from your code ([Wii U](../platforms/wiiu.md#limitations-that-affect-your-code)) |
| MSYS2 + GNU make: `multiple target patterns` | configure with `-DCMAKE_DEPENDS_USE_COMPILER=OFF` |
| Android: `find_package(wiistero)` finds nothing | the NDK toolchain only searches its sysroot: add `-DCMAKE_FIND_ROOT_PATH=<unpacked pack>` ([Android](../platforms/android.md)) |

## Still stuck?

Collect: the Wiistero version (`WIISTERO_VERSION_STRING`), the platform (`WIISTERO_PLATFORM_NAME`), the strategy, a `Debug` log and the error
codes you receive, and open an issue at [faqro/wiistero](https://github.com/faqro/wiistero/issues). Console, Android and iOS problems can be
filed there too; they will be routed to the right repository.
