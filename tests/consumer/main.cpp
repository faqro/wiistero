// Verifies that a downstream project can consume Wiistero through FetchContent and the public headers.
#include <cstdio>

#include "wiistero/wiistero.hpp"

int main() {
    wiistero::WiisteroConfig config;
    config.appId = "consumer-smoke-test";
    config.strategy = wiistero::SignalingStrategy::Nostr;
    config.ice.useDefaultServers = true;

    wiistero::Client client(config);
    if (!client.initialize()) {
        std::fprintf(stderr, "initialize failed: %s\n", client.lastError().c_str());
        return 1;
    }
    std::printf("wiistero %s (Trystero %s) user %s\n", WIISTERO_VERSION, WIISTERO_TRYSTERO_VERSION, client.userId().c_str());
    client.shutdown();
    return 0;
}
