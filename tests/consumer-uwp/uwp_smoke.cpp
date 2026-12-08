// Smoke test for the UWP pack: this is linked into an AppContainer DLL (nothing here can run without a package), so the
// test is that every symbol of the pack resolves against the UWP import libraries.
#include "wiistero/wiistero.hpp"

extern "C" __declspec(dllexport) int wiistero_uwp_smoke() {
    wiistero::WiisteroConfig config;
    config.appId = "uwp-smoke-test";
    config.strategy = wiistero::SignalingStrategy::Nostr;
    wiistero::Client client(config);
    if (!client.initialize()) return 1;
    auto room = client.joinRoom("smoke");
    if (room) room->leave();
    client.shutdown();
    return 0;
}
