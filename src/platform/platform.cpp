#include "platform/platform.hpp"

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "wiistero/spi/platform.h"

namespace wiistero {
namespace platform {
namespace {

std::atomic<const wsp_platform*> gRegistered{nullptr};

// Offset just past a member, for the struct_size check of older modules.
#define WSP_END_OF(member) (offsetof(wsp_platform, member) + sizeof(static_cast<const wsp_platform*>(nullptr)->member))

bool tableAcceptable(const wsp_platform* p) {
    return p && p->spi_version == WSP_SPI_VERSION && p->struct_size >= WSP_END_OF(sleep_ms) && p->net_init &&
           p->net_shutdown && p->tcp_connect && p->sock_send && p->sock_recv && p->sock_close && p->sleep_ms;
}

const wsp_platform& active() {
    const wsp_platform* p = gRegistered.load(std::memory_order_acquire);
    if (p) return *p;
    static const wsp_platform* linked = [] {
        const wsp_platform* d = wsp_platform_default();
        if (!tableAcceptable(d)) {
            std::fprintf(stderr, "wiistero: the linked platform module does not implement SPI version %d\n", WSP_SPI_VERSION);
            std::abort();
        }
        return d;
    }();
    return *linked;
}

} // namespace

bool networkInit() { return active().net_init() != 0; }
void networkShutdown() { active().net_shutdown(); }

bool connectTcp(const std::string& host, uint16_t port, uint32_t timeoutMs, intptr_t& sock, std::string& error) {
    char message[160] = {0};
    intptr_t s = -1;
    if (active().tcp_connect(host.c_str(), port, timeoutMs, &s, message, sizeof message)) {
        sock = s;
        return true;
    }
    error = message[0] ? message : "TCP connect failed to " + host;
    return false;
}

int sockSend(intptr_t sock, const uint8_t* data, size_t len) { return active().sock_send(sock, data, len); }
int sockRecv(intptr_t sock, uint8_t* buf, size_t cap) { return active().sock_recv(sock, buf, cap); }
void sockClose(intptr_t sock) { active().sock_close(sock); }

size_t gatherEntropy(uint8_t* out, size_t len) {
    const wsp_platform& p = active();
    if (p.struct_size < WSP_END_OF(entropy) || !p.entropy) return 0;
    return p.entropy(out, len);
}

void sleepMs(uint32_t ms) { active().sleep_ms(ms); }

std::string systemCaBundlePem() {
    const wsp_platform& p = active();
    if (p.struct_size < WSP_END_OF(ca_bundle_pem) || !p.ca_bundle_pem) return {};
    const char* pem = p.ca_bundle_pem();
    return pem ? std::string(pem) : std::string();
}

} // namespace platform
} // namespace wiistero

extern "C" int wsp_platform_register(const wsp_platform* platform) {
    if (!platform) {
        wiistero::platform::gRegistered.store(nullptr, std::memory_order_release);
        return 0;
    }
    if (!wiistero::platform::tableAcceptable(platform)) return 1;
    wiistero::platform::gRegistered.store(platform, std::memory_order_release);
    return 0;
}
