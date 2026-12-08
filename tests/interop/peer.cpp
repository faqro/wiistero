// Interoperability test peer. Joins a room with Wiistero and behaves according to simple commands
// sent over the "cmd" action by the Node orchestrator (tests/interop/run-interop.mjs), printing
// machine-readable lines to stdout. The behaviour itself lives in peer_session.hpp.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "peer_session.hpp"

using namespace wiistero;

static std::string arg(int argc, char** argv, const char* name, const char* def = "") {
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

int main(int argc, char** argv) {
    wiistero_test::PeerSessionOptions o;
    WiisteroConfig& cfg = o.config;
    cfg.appId = arg(argc, argv, "--app", "wiistero-interop");
    cfg.password = arg(argc, argv, "--password");
    std::string strategy = arg(argc, argv, "--strategy", "nostr");
    cfg.strategy = strategy == "mqtt"       ? SignalingStrategy::MQTT
                   : strategy == "wsrelay"  ? SignalingStrategy::WsRelay
                   : strategy == "supabase" ? SignalingStrategy::Supabase
                   : strategy == "firebase" ? SignalingStrategy::Firebase
                   : strategy == "torrent"  ? SignalingStrategy::Torrent
                                            : SignalingStrategy::Nostr;
    cfg.relay.supabaseKey = arg(argc, argv, "--supabase-key");
    cfg.relay.firebasePath = arg(argc, argv, "--firebase-path");
    cfg.relay.firebaseAuth = arg(argc, argv, "--firebase-auth");
    std::string relay = arg(argc, argv, "--relay");
    // --relay accepts one URL or a comma-separated list
    for (size_t pos = 0; pos < relay.size();) {
        size_t end = relay.find(',', pos);
        if (end == std::string::npos) end = relay.size();
        if (end > pos) cfg.relay.urls.push_back(relay.substr(pos, end - pos));
        pos = end + 1;
    }
    cfg.trickleIce = arg(argc, argv, "--trickle", "1") != "0";
    cfg.tls.verifyPeer = arg(argc, argv, "--verify-tls", "1") != "0";
    std::string caFile = arg(argc, argv, "--ca-file");
    if (!caFile.empty()) {
        std::FILE* f = std::fopen(caFile.c_str(), "rb");
        if (f) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) cfg.tls.caBundlePem.append(buf, n);
            std::fclose(f);
        }
    }
    if (arg(argc, argv, "--stun") == "none") cfg.ice.useDefaultServers = false;
    std::string identity = arg(argc, argv, "--identity-file");
    if (!identity.empty()) cfg.identityPath = identity;
    cfg.maxUsers = static_cast<uint32_t>(std::atoi(arg(argc, argv, "--max-users", "0").c_str()));
    if (std::getenv("WIISTERO_NO_WORKER")) cfg.useWorkerThread = false; // single-threaded engine driven by update()
    cfg.relay.warnOnRelayFailure = false;
    if (arg(argc, argv, "--debug") == "1") setLogLevel(LogLevel::Debug);

    o.timeoutSec = std::atoi(arg(argc, argv, "--timeout", "60").c_str());
    o.roomId = arg(argc, argv, "--room", "room-1");
    // A slow game loop (like a 20 fps console game) must not lose messages that arrive in between update() calls.
    const char* ms = std::getenv("WIISTERO_UPDATE_MS");
    o.updateMs = ms ? std::atoi(ms) : 5;
    o.line = [](const std::string& s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    return wiistero_test::runPeerSession(o);
}
