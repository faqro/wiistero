# API reference

Everything is in the `wiistero` namespace and included by one header:

```cpp
#include <wiistero/wiistero.hpp>
```

C++17. The headers live in [`include/wiistero/`](../../include/wiistero); this page is organized by header. Configuration structures are
described in the [configuration reference](configuration.md). For how the pieces fit together, read [Concepts](../guides/concepts.md) first.

**Threading.** Networking runs on a worker thread. Every user callback is queued and runs inside `Client::update()` / `Room::update()`
on the calling thread. Call the API from that thread. The one exception is `Action::ReceiveGate`, which runs on the network thread.

| Header | Contents |
| --- | --- |
| `client.hpp` | [`Client`](#client) |
| `room.hpp` | [`Room`](#room) |
| `action.hpp` | [`Action`](#action), [`RequestAction`](#requestaction), [`SendOptions`](#sendoptions), [`RequestOptions`](#requestoptions-and-requestresult) |
| `types.hpp` | [`Payload`](#payload), [`Status`](#status), [`CancelToken`](#canceltoken), [context and event structs](#events-and-contexts) |
| `json.hpp` | [`Json`](#json) |
| `config.hpp` | [`WiisteroConfig`](configuration.md) and its parts, [default lists](#default-lists) |
| `http.hpp` | [minimal HTTP/HTTPS helper](#http-minimal) (`httpRequest`, `httpGet`) |
| `identity.hpp` | [`UserIdentity`](#useridentity) |
| `clock.hpp`, `entropy.hpp`, `log.hpp` | [clock](#clock), [entropy](#entropy), [logging](#logging) |
| `transports/*.hpp` | [custom signaling](#custom-signaling-topictransport) and the strategy tags |
| `version.hpp` | [version macros](#version-macros) |
| `spi/*.h` | the Platform SPI: see [platform development](../platform-development/spi.md) |

---

## Client

`class Client` owns the networking worker, the user identity and the configuration shared by rooms. Not copyable. `using WiisteroClient = Client;`

| Member | Description |
| --- | --- |
| `explicit Client(WiisteroConfig config)` | stores the configuration; nothing runs yet |
| `bool initialize()` | initializes networking and cryptography and starts the worker. **Never blocks on the network.** Returns `false` on failure; see `lastError()` |
| `bool isInitialized() const` | |
| `std::shared_ptr<Room> joinRoom(const std::string& roomId)` | creates a `Room` and joins it. Returns `nullptr` if the room ID is empty, the configuration is invalid, identity setup failed, or this app ID and room ID are already joined |
| `void update()` | dispatches queued callbacks for every room of this client |
| `void shutdown()` | leaves all rooms and stops the worker |
| `std::shared_ptr<Room> reconnectWithStrategy(room, strategy)` | leaves `room` and rejoins the same room ID with `strategy`. Returns the **new** room: register actions and handlers again. `relay.urls` is left as it is |
| `reconnectWithStrategy(room, strategy, relayUrls)` | the same, with the relay URL list to use from now on (empty = the strategy's defaults) |
| `void setStrategy(strategy)` | strategy for rooms joined from now on |
| `void setStrategy(strategy, relayUrls)` | strategy and relay URLs for rooms joined from now on. One initialized client can serve every backend |
| `void setRelayUrls(relayUrls)` | relay URLs for rooms joined from now on; joined rooms keep theirs |
| `const WiisteroConfig& config() const` | the configuration |
| `const std::string& lastError() const` | the last initialization error (empty if none) |
| `std::string userId() const` | the user ID shared by every room of this client (valid after `initialize()`) |
| `std::string exportIdentity() const` | the user identity in Trystero's `trystero_uk_...` format (empty if unavailable) |

---

## Room

`class Room` is a joined Trystero-compatible room. Normally obtained from `Client::joinRoom`; it can also be constructed with
`Room(Client&)` and joined with `join()`. Not copyable.

| Member | Description |
| --- | --- |
| `bool join(const std::string& roomId)` | joins; `false` if already joined, the configuration is invalid or identity setup failed |
| `void leave()` | announces departure to peers and closes every connection. Safe to call twice |
| `bool isConnected() const` | `true` after `join()` succeeded and until `leave()` |
| `const std::string& roomId() const` | |
| `std::string getPeerId() const`, `getUserId() const` | the local peer and user IDs |
| `SelfInfo getSelf() const` | local `peerId`, `userId`, `roomId` and whether the identity persists |
| `std::vector<std::string> getPeers() const` | peer IDs of the authenticated, active peers |
| `std::vector<PeerInfo> getPeerInfos() const` | the same with user IDs |
| `std::map<std::string, std::vector<std::string>> getUsers() const` | user ID to peer IDs, excluding the local user |
| `void ping(peerId, callback, timeoutMs = 0)` | round-trip time in milliseconds over the data channel; `callback(const Status&, uint32_t roundTripMs)` |
| `Action makeAction(const std::string& name)` | creates a message channel ([guide](../guides/actions.md)) |
| `RequestAction makeRequestAction(const std::string& name)` | creates a request/response channel |
| `void update()` | dispatches queued events and messages for this room |

Event subscriptions each return an `Unsubscribe` (`std::function<void()>`); call it to remove the handler:

| Function | Handler argument |
| --- | --- |
| `onPeerJoin`, `onPeerLeave` | `const PeerEvent&` |
| `onUserJoin`, `onUserLeave` | `const UserEvent&` |
| `onError` | `const ErrorInfo&` |
| `onConnectionState` | `const ConnectionStateEvent&` |
| `onRelayState` | `const RelayStateEvent&` |

---

## Action

`class Action` is a named message channel, `room.makeAction(name)` in Trystero. Handles are cheap to copy; a default-constructed one is
invalid. Names are 1 to 32 UTF-8 bytes and must not start with `@_`.

| Member | Description |
| --- | --- |
| `bool valid() const`, `const std::string& name() const` | |
| `bool send(const Payload&, SendOptions = {})` | queues the payload for every active peer (or `options.targets`). Returns `false` if the action is invalid or the room was left; delivery results arrive through `options.onComplete` |
| `send(const std::string&)`, `send(const char*)`, `send(const Json&)`, `send(const uint8_t*, size_t)`, `send(const Bytes&)` | convenience overloads, each with an optional `SendOptions`: text, JSON, binary |
| `bool sendTo(peerId, ...)` | the same overloads for one peer |
| `Unsubscribe onMessage(MessageHandler)` | `void(const Payload&, const PeerContext&)`, called from `update()` |
| `Unsubscribe onBytes(RawHandler)` | `void(const std::string& peerId, const uint8_t* data, size_t length)`: the payload's bytes as sent |
| `void onReceive(ReceiveGate)` | `bool(const ReceiveContext&)`: return `false` to reject an incoming transfer. **Runs on the network thread**: keep it short and thread-safe |
| `Unsubscribe onReceiveProgress(ProgressHandler)` | `void(double progress, const PeerContext&)` for an incoming chunked transfer |
| `void setPayloadFilter(PayloadFilter)` | `bool(const std::string& peerId, const uint8_t* data, size_t length)`: sees a received payload before it is decoded; return `false` to drop it. **Runs on the network thread** |

### SendOptions

| Field | Description |
| --- | --- |
| `std::vector<std::string> targets` | empty = broadcast; otherwise only these peer IDs |
| `std::optional<Json> metadata` | delivered to the receiver in `PeerContext::metadata` (about 16 KB at most) |
| `std::function<void(double, const PeerContext&)> onProgress` | called per peer with 0 to 1 as data is handed to the data channel |
| `std::function<void(const Status&)> onComplete` | called once all targets finished or failed |
| `CancelToken cancel` | cancels the send |

## RequestAction

Request/response over the same wire format (`makeAction(name, {kind: 'request'})` in Trystero).

| Member | Description |
| --- | --- |
| `bool valid() const` | |
| `bool request(const Payload& data, RequestOptions options, ResultCallback callback)` | asks `options.target`. `callback(const RequestResult&)` runs from `update()` |
| `void onRequest(RequestHandler)` | `std::optional<Payload>(const Payload&, const PeerContext&)`: return the response. Returning `std::nullopt` (or throwing) sends an error response |
| `void onReceive(ReceiveGate)` | as for `Action` |

### RequestOptions and RequestResult

`RequestOptions`: `std::string target` (required), `std::optional<Json> metadata`, `uint32_t timeoutMs = 0` (0 = no timeout),
`onProgress`, `CancelToken cancel`. `RequestResult`: `Status status` and `Payload payload` (valid when `status.ok`).

---

## Payload

Matches Trystero's three wire formats.

```cpp
struct Payload {
    enum class Kind { Text, Json, Binary };
    Kind kind;
    std::string text;       // Kind::Text
    Json json;              // Kind::Json
    Bytes bytes;            // Kind::Binary   (Bytes = std::vector<uint8_t>)

    static Payload fromText(std::string);
    static Payload fromJson(Json);
    static Payload fromBinary(Bytes);
    static Payload fromBinary(const uint8_t*, size_t);

    Bytes toBytes() const;  // as sent on the wire: UTF-8, serialized JSON, or raw bytes
    size_t byteLength() const;
    bool isText() const; bool isJson() const; bool isBinary() const;
};
```

## Status

```cpp
enum class ErrorKind { None, Aborted, Disconnected, Timeout, Rejected, Failed };
struct Status {
    bool ok; ErrorKind kind; std::string message;
    explicit operator bool() const;              // ok
    static Status success();
    static Status failure(ErrorKind, std::string);
};
```

## CancelToken

Cooperative cancellation (an `AbortSignal` equivalent). Copies share state: `cancel()` and `cancelled()`.

## Events and contexts

| Type | Fields |
| --- | --- |
| `PeerContext` | `peerId`, `userId`, `std::optional<Json> metadata`: the verified sender of a message |
| `ReceiveContext` (: `PeerContext`) | `uint64_t byteLength`: the size of the incoming payload |
| `PeerEvent` | `peerId`, `userId` |
| `UserEvent` | `userId`, `peerId` (the peer that triggered it) |
| `PeerInfo` | `peerId`, `userId`, `direct`, `hops` (always a direct connection today) |
| `SelfInfo` | `peerId`, `userId`, `roomId`, `persistentIdentity` |
| `ConnectionStateEvent` | `peerId`, `ConnectionState state` (`New`, `Connecting`, `Connected`, `Disconnected`, `Failed`, `Closed`) |
| `RelayStateEvent` | `url`, `RelayState state` (`Connecting`, `Connected`, `Disconnected`, `Failed`) |
| `ErrorInfo` | `code`, `message`, `peerId`, `appId`, `roomId`, `turnConfigured` |

`toString(ConnectionState)` and `toString(RelayState)` give readable names.

### Errors

`ErrorInfo::code` follows Trystero 0.27.0, plus two Wiistero codes:

| Code | Meaning |
| --- | --- |
| `relay-failed` | all signaling relays failed, or the strategy is misconfigured (a missing `relay.urls`, `supabaseKey` or `customFactory`) |
| `peer-connect-failed` | a WebRTC connection could not be established |
| `decrypt-failed` | a signaling message could not be decrypted (wrong password or app/room) |
| `handshake-failed` | a peer failed the identity handshake and was dropped |
| `room-full` | the room reached its `maxUsers` |
| `peer-error` | an error on a peer's connection |
| `identity-failed` | the room key or signing key could not be created |
| `message-queue-full` | *(Wiistero)* `update()` was not called often enough and incoming messages were dropped |

---

## Json

A minimal JSON value whose `dump()` is byte-compatible with `JSON.stringify`.

```cpp
Json j = Json::object();
j.set("name", "ada");            // returns Json&, insertion ordered
j.set("hp", 10);
Json list = Json::array();
list.push(1);
j.set("items", list);

j.get("hp").asInt();             // 10; get() returns a shared null for a missing key
j.get("missing").asInt(-1);      // -1: the fallback
std::string text = j.dump();     // {"name":"ada","hp":10,"items":[1]}

Json parsed;
std::string error;
if (!Json::parse(text, parsed, &error)) { /* error describes the problem; nesting deeper than 64 is rejected */ }
```

| Group | Members |
| --- | --- |
| Construct | `Json()` (null), from `bool`, `int`, `unsigned`, `int64_t`, `uint64_t`, `double`, `const char*`, `std::string`, `std::string_view`; `Json::array()`, `Json::object()` |
| Inspect | `type()`, `isNull/isBool/isNumber/isString/isArray/isObject()` |
| Read | `asBool(fallback)`, `asNumber(fallback)`, `asInt(fallback)`, `asString()`, `asString(fallback)` |
| Array | `size()`, `items()`, `push(v)`, `at(i)` |
| Object | `members()`, `find(key)`, `has(key)`, `set(key, v)`, `operator[](key)`, `get(key)` |
| Text | `dump()`, `dump(std::string&)`, `static bool parse(text, out, error*, maxDepth = 64)` |
| Compare | `==`, `!=` |

Numbers are doubles, as in JavaScript, so integers above 2^53 lose precision. `jsonEscapeString(sv, out)` appends a string literal with
`JSON.stringify` escaping.

---

## UserIdentity

An ECDSA P-256 key pair whose public key hashes to the user ID. Usually you do not use it directly: set `identityPath` and read
`client.userId()`.

| Member | Description |
| --- | --- |
| `static std::shared_ptr<UserIdentity> generate()` | a new identity |
| `static std::shared_ptr<UserIdentity> import(const std::string&)` | from a `trystero_uk_...` key or a JSON string holding a P-256 private JWK |
| `userId()`, `publicKey()` | the user ID, the public key as `x.y` |
| `exportKey()` | the private key in Trystero's format |
| `Bytes sign(const Bytes&)` | a 64-byte low-S ECDSA-SHA256 signature |

---

## Clock

```cpp
int64_t unixTime();                  // Unix seconds as Wiistero sees them: system clock plus the correction
void setClockOffset(int64_t seconds);  // pins the correction and stops relay-based learning; callable at any time
```

Use `unixTime()` instead of `time()` where it matters. Some consoles store local time without a time zone, so their system clock is hours
off UTC; by default Wiistero learns the correction from the HTTP `Date` header of its relay connections (`config.clock.syncFromRelays`).

## HTTP (minimal)

An explicitly minimal HTTP/1.1 (+ TLS) helper built on the same socket/mbedTLS stack as the signaling clients. Intended for small control
calls from games—fetching TURN credentials, querying a signaling/lobby server, or connectivity checks—especially on consoles without a
general-purpose HTTP library. It does **not** implement cookies, compression, HTTP/2, multipart uploads, or streaming bodies.

```cpp
wiistero::HttpRequest req;
req.url = "https://example.com/turn-credentials";
req.headers["Authorization"] = "Bearer " + token;
auto cancel = wiistero::httpRequest(client, req, [](const wiistero::HttpResponse& res) {
    if (res.ok && res.status == 200) {
        // parse res.body with wiistero::Json
    }
});

// Simple GET convenience wrapper:
wiistero::httpGet(client, "http://gstatic.com/", [](const wiistero::HttpResponse& res) { ... });
```

| Field / Function | Notes |
| --- | --- |
| `HttpRequest::url`, `method` | `http://` or `https://` URL; default method `"GET"` (`HEAD`, `POST`, `PUT`, `PATCH`, `DELETE`, … supported) |
| `HttpRequest::headers`, `body` | extra request headers (CR/LF rejected); `Content-Type` defaults to `application/json` when a body is sent |
| `HttpRequest::timeoutMs` | total deadline across redirects (default `20000` ms) |
| `HttpRequest::maxBodyBytes` | decoded response body cap (default `1 MiB`) |
| `HttpRequest::maxRedirects` | `3xx` redirects to follow (default `3`; `0` disables); strips `Authorization`/`Cookie` on cross-origin redirects; `303` and `301`/`302` on `POST` become `GET` |
| `HttpRequest::hasTlsOverride`, `tls` | defaults to `client.config().tls`; set `hasTlsOverride = true` to override per request |
| `HttpResponse::ok`, `status`, `headers`, `body`, `error` | `ok` is `true` for any complete HTTP response (including `4xx`/`5xx`); `header(name)` performs case-insensitive lookup |
| `httpRequest(client, req, onDone)` | runs on the client's worker thread and invokes `onDone` inside `Client::update()`. Returns an `HttpCancel` handle |

If `client` is not initialized, `onDone` is invoked synchronously with `ok == false`. On consoles without a system trust store, supply
`tls.caBundlePem` (or explicitly set `tls.verifyPeer = false`) just as for relay connections.

## Entropy

```cpp
void addEntropy(const uint8_t* data, size_t length);   // mixes extra entropy into the CSPRNG; thread-safe
```

Recommended on platforms without a documented hardware RNG (the Wii, the Wii U): call it with controller timing and similar noise before
`Client::initialize()` and periodically afterwards.

## Logging

```cpp
enum class LogLevel { Debug, Info, Warn, Error, Off };
using LogHandler = std::function<void(LogLevel, const std::string&)>;

void setLogHandler(LogHandler);   // default: stderr, Warn and above; thread-safe
void setLogLevel(LogLevel);
```

The handler can be called from any thread; make it thread-safe.

## Default lists

```cpp
const std::vector<std::string>& defaultNostrRelays();    // 30 relays copied from Trystero 0.27.0
const std::vector<std::string>& defaultMqttBrokers();    // 4 brokers
const std::vector<std::string>& defaultTorrentTrackers();
std::vector<IceServer> defaultIceServers();              // Google stun, stun1, stun2 (19302) and stun.cloudflare.com:3478
```

## Custom signaling: `TopicTransport`

`<wiistero/transports/custom.hpp>`. Implement a publish/subscribe transport and hand it over with `SignalingStrategy::Custom` and
`relay.customFactory`. See [Signaling strategies](../guides/signaling.md#custom).

```cpp
class TopicTransport {
public:
    using Receive = std::function<void(const std::string& topic, const std::string& message)>;
    virtual void subscribe(const std::vector<std::string>& topics, Receive receive) = 0;
    virtual void publish(const std::string& topic, const std::string& message, bool isAnnouncement) = 0;
    virtual bool ready() const = 0;
    virtual void poll() {}                    // every networking tick
    virtual bool failed() const { return false; }
    virtual void close() {}
};
```

All members run on the networking thread. The other `transports/*.hpp` headers (`nostr.hpp`, `mqtt.hpp`, `wsrelay.hpp`, `supabase.hpp`,
`torrent.hpp`, `firebase.hpp`) only provide a function returning the matching `SignalingStrategy` value, in the style of Trystero's
imports (`transports::nostr()`).

## Version macros

`<wiistero/version.hpp>` (generated; included by `wiistero.hpp`):

| Macro | Example | Meaning |
| --- | --- | --- |
| `WIISTERO_VERSION_STRING` | `"0.27.0a7"` | the release version ([versioning](versioning.md)) |
| `WIISTERO_PROTOCOL_VERSION` | `"0.27.0"` | the Trystero version whose wire protocol this release speaks |
| `WIISTERO_STAGE` | `"a"` | `a`, `b`, `rc` or `r` |
| `WIISTERO_REVISION` | `7` | the counter `N` |
| `WIISTERO_PLATFORM_PATCH` | `0` | the `-pK` suffix, 0 for a plain release |
| `WIISTERO_SPI_VERSION` | `1` | the Platform SPI version this library implements |
| `WIISTERO_PLATFORM_NAME` | `"hosted"` | the platform module this library was built with |

---

## Platform SPI (summary)

The C interface in `<wiistero/spi/platform.h>` through which the core reaches the operating system. Game code never uses it; platform
developers implement it. See [The Platform SPI](../platform-development/spi.md).
