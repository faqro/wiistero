# Signaling strategies

Before two peers can open a WebRTC connection they have to exchange a few small messages (who is in the room, offers, answers, ICE
candidates). That exchange is **signaling**, and a **strategy** is the kind of service that carries it. Signaling messages are encrypted
with a key derived from the app ID, room ID and password ([Identity and security](security.md)), so the service cannot read them, and once the
peers are connected no game data goes through it.

Both sides of a room must use the **same strategy** (and app ID, room ID and password). A Nostr room and an MQTT room never see each other.

```cpp
config.strategy = SignalingStrategy::Nostr;   // the default
```

## Choosing a strategy

| Strategy | Needs setup? | Default servers | Pick it when |
| --- | --- | --- | --- |
| `Nostr` | no | 30 public relays (5 used per room) | you want zero setup. The default, and what Trystero uses by default |
| `MQTT` | no | 4 public brokers | Nostr relays are unreachable or blocked on your network |
| `WsRelay` | **yes**: you host a relay | none: `relay.urls` is required | you want control and reliability for a shipped game |
| `Supabase` | a Supabase project | none (`appId` is the project URL) | you already use Supabase |
| `Torrent` | no | 3 public WebTorrent trackers | you want a tracker-based approach; heavier on the client |
| `Firebase` | a Firebase Realtime Database | none (`appId` is the database URL) | you already use Firebase |
| `Custom` | **yes**: you implement a transport | none | you have your own backend, or a Trystero game using `createTopicStrategy()` |

**For a shipped game**, public relays are free but not under your control and may rate-limit or disappear. The robust options are to run your
own `WsRelay` (Trystero's `@trystero-p2p/ws-relay` package includes a reference server), or to let the game fall back from one strategy to
another ([below](#switching-at-run-time)).

## Configuring relays

`RelayConfig` (in `config.relay`) controls the servers:

```cpp
config.relay.urls = {"wss://relay.example.com/"};   // replaces the defaults; ws:// and wss:// URLs
config.relay.redundancy = 3;                        // how many default relays to use (ignored when urls is set)
config.relay.automaticReconnect = true;             // reconnect with back-off (default)
```

Wiistero picks the same default relays as Trystero for the same app ID, so a Wiistero peer and a browser peer that both use the defaults land on the
same servers. The default lists are available as `defaultNostrRelays()`, `defaultMqttBrokers()` and `defaultTorrentTrackers()`.

`wss://` connections are verified against the platform's trust store, or `config.tls.caBundlePem` on platforms without one (all consoles).
See [Identity and security](security.md#tls).

## Strategy details

### Nostr

Messages are Nostr ephemeral events (kinds 20000 to 29999) signed with a throwaway key. Needs `wss://` relays. If the relays are unreachable
you will get a `relay-failed` error. Nostr events carry timestamps, so a wrong clock can make a peer invisible; Wiistero corrects it
([clock](../reference/api.md#clock)). Wire details: [Nostr](../reference/protocol/nostr.md).

### MQTT

MQTT 3.1.1 over WebSocket. Credentials may be given in the URL (`wss://user:pass@host/`). Wire details: [MQTT](../reference/protocol/mqtt.md).

### ws-relay (self-hosted)

```cpp
config.strategy = SignalingStrategy::WsRelay;
config.relay.urls = {"wss://relay.example.com/"};    // required; without it you get a relay-failed error
```

A tiny JSON pub/sub server over WebSocket. Details and limits of the reference server: [ws-relay](../reference/protocol/wsrelay.md).

### Supabase

```cpp
config.strategy = SignalingStrategy::Supabase;
config.appId = "https://<ref>.supabase.co";          // the project URL
config.relay.supabaseKey = "<anon public key>";
```

Uses Supabase Realtime broadcast channels. [Details](../reference/protocol/supabase.md).

### Torrent

```cpp
config.strategy = SignalingStrategy::Torrent;        // trackers from RelayConfig::urls, or the defaults
```

Uses WebTorrent trackers as matchmakers. Trickle ICE is always off for this strategy. [Details](../reference/protocol/torrent.md).

### Firebase

```cpp
config.strategy = SignalingStrategy::Firebase;
config.appId = "https://<db>.firebaseio.com";        // the database URL
config.relay.firebasePath = "__trystero__";          // optional root node (the default)
config.relay.firebaseAuth = "";                      // optional ID token or database secret
```

Talks to the Realtime Database over its REST and server-sent-events API. [Details](../reference/protocol/firebase.md).

### Custom

Implement `TopicTransport` (in `<wiistero/transports/custom.hpp>`) to carry messages through any backend:

```cpp
class MyTransport : public wiistero::TopicTransport {
public:
    void subscribe(const std::vector<std::string>& topics, Receive receive) override;   // remember `receive`, subscribe to the topics
    void publish(const std::string& topic, const std::string& message, bool isAnnouncement) override;
    bool ready() const override;                  // true once connected and subscribed
    void poll() override {}                       // optional: called every networking tick
    void close() override {}                      // optional: called when the room is left
};

config.strategy = SignalingStrategy::Custom;
config.relay.customFactory = [](const std::string& url) { return std::make_unique<MyTransport>(url); };
```

Topics and messages are opaque strings that Wiistero produces; the transport only has to deliver each message to every subscriber of the topic
(except the publisher). All methods run on the networking thread and must not block for long. The header documents the contract in full.

## Switching at run time

One initialized `Client` serves every strategy. `setStrategy(strategy, relayUrls)` changes the backend for rooms joined **from then on**; rooms
already joined keep theirs. `reconnectWithStrategy(room, strategy, relayUrls)` leaves a room and rejoins it with another strategy, and returns
the new `Room`:

```cpp
client.setStrategy(SignalingStrategy::MQTT, {"wss://broker.emqx.io:8084/mqtt"});   // empty list = that strategy's default brokers
auto room = client.joinRoom("ABCD");                                               // the same room code, on the other backend
```

Do not destroy and re-create a `Client` to change the backend. When to give up on one backend and in what order to try the next (for
example after a `relay-failed` error, or if no peer shows up) is game policy; the library does not decide it for you.

Because the two backends never see each other, a game that falls back has to make sure that the other players fall back too, for example by
trying the same order of strategies with the same timeouts, or by letting the player choose.

## Next

[Identity and security](security.md) · [Troubleshooting](troubleshooting.md) · [Configuration reference](../reference/configuration.md)
