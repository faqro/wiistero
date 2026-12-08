#include "wiistero/config.hpp"
#include "wiistero/entropy.hpp"
#include "wiistero/types.hpp"

#include "crypto/crypto.hpp"

namespace wiistero {

void addEntropy(const uint8_t* data, size_t length) { crypto::addEntropy(data, length); }

Bytes Payload::toBytes() const {
    switch (kind) {
    case Kind::Text: return Bytes(text.begin(), text.end());
    case Kind::Json: {
        std::string s = json.dump();
        return Bytes(s.begin(), s.end());
    }
    case Kind::Binary: return bytes;
    }
    return {};
}

size_t Payload::byteLength() const {
    switch (kind) {
    case Kind::Text: return text.size();
    case Kind::Json: return json.dump().size();
    case Kind::Binary: return bytes.size();
    }
    return 0;
}

const char* toString(ConnectionState s) {
    switch (s) {
    case ConnectionState::New: return "new";
    case ConnectionState::Connecting: return "connecting";
    case ConnectionState::Connected: return "connected";
    case ConnectionState::Disconnected: return "disconnected";
    case ConnectionState::Failed: return "failed";
    case ConnectionState::Closed: return "closed";
    }
    return "unknown";
}

const char* toString(RelayState s) {
    switch (s) {
    case RelayState::Connecting: return "connecting";
    case RelayState::Connected: return "connected";
    case RelayState::Disconnected: return "disconnected";
    case RelayState::Failed: return "failed";
    }
    return "unknown";
}

const std::vector<std::string>& defaultNostrRelays() {
    // From @trystero-p2p/nostr 0.27.0 (defaultRelayUrls).
    static const std::vector<std::string> relays = {
        "wss://bucket.coracle.social",   "wss://fanfares.nostr1.com",      "wss://no.str.cr",
        "wss://nostr-01.yakihonne.com",  "wss://nostr-pub.wellorder.net",  "wss://nostr.azzamo.net",
        "wss://nostr.chaima.info",       "wss://nostr.data.haus",          "wss://nostr.hifish.org",
        "wss://nostr.liberty.fans",      "wss://nostr.overmind.lol",       "wss://nostr.sathoarder.com",
        "wss://nostrelay.circum.space",  "wss://relay.angor.io",           "wss://relay.ditto.pub",
        "wss://relay.dwadziesciajeden.pl", "wss://relay.fundstr.me",       "wss://relay.guggero.org",
        "wss://relay.masize.com",        "wss://relay.minibolt.info",      "wss://relay.mostro.network",
        "wss://relay.nostr.com",         "wss://relay.nostr.net",          "wss://relay.nostrhub.fr",
        "wss://relay.notoshi.win",       "wss://relay.primal.net",         "wss://relay.snort.social",
        "wss://relay.wavlake.com",       "wss://soloco.nl",                "wss://yabu.me"};
    return relays;
}

const std::vector<std::string>& defaultMqttBrokers() {
    // From @trystero-p2p/mqtt 0.27.0 (defaultRelayUrls).
    static const std::vector<std::string> brokers = {
        "wss://broker.emqx.io:8084/mqtt", "wss://public:public@public.cloud.shiftr.io",
        "wss://broker.hivemq.com:8884/mqtt", "wss://test.mosquitto.org:8081/mqtt"};
    return brokers;
}

const std::vector<std::string>& defaultTorrentTrackers() {
    // From @trystero-p2p/torrent 0.27.0 (defaultRelayUrls).
    static const std::vector<std::string> trackers = {
        "wss://open.ftorrent.com", "wss://tracker.webtorrent.dev", "wss://tracker.openwebtorrent.com",
        "wss://tracker.btorrent.xyz", "wss://tracker.files.fm:7073/announce"};
    return trackers;
}

std::vector<IceServer> defaultIceServers() {
    return {{{"stun:stun.l.google.com:19302"}, "", ""},
            {{"stun:stun1.l.google.com:19302"}, "", ""},
            {{"stun:stun2.l.google.com:19302"}, "", ""},
            {{"stun:stun.cloudflare.com:3478"}, "", ""}};
}

} // namespace wiistero
