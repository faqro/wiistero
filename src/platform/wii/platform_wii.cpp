// Nintendo Wii platform layer (devkitPPC + libogc).
//
// STATUS: written against the libogc networking API but NOT compiled or run in this repository's CI
// (no devkitPPC toolchain was available when it was written). Treat it as the porting starting point
// described in docs/wii.md.
#include <gccore.h>
#include <network.h>
#include <ogc/es.h>
#include <ogc/lwp_watchdog.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <thread>

#include "platform/platform.hpp"

namespace wiistero {
namespace platform {

namespace {
std::mutex gNetMutex;
int gNetRefs = 0;
std::atomic<int> gNetState{0}; // 0 = not started, 1 = starting, 2 = ready, 3 = failed
std::mutex gResolveMutex;      // net_gethostbyname() is not re-entrant

constexpr uint32_t kNetReadyTimeoutMs = 30000;

// Non-blocking libogc sockets report negative errno values.
bool isWouldBlock(int rc) { return rc == -EAGAIN || rc == -EWOULDBLOCK || rc == -EINPROGRESS || rc == -EALREADY; }

uint64_t mixIn(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    return h;
}
} // namespace

bool networkInit() {
    std::lock_guard<std::mutex> lock(gNetMutex);
    if (gNetRefs++ == 0) {
        gNetState = 1;
        // net_init() blocks until the IOS network stack is configured (can take many seconds), so it
        // runs on a helper thread; connectTcp() waits for it, keeping Client::initialize() non-blocking.
        std::thread([] {
            for (int attempt = 0; attempt < 10; attempt++) {
                s32 rc = net_init();
                if (rc == 0) {
                    gNetState = 2;
                    return;
                }
                if (rc != -EAGAIN && rc != -EBUSY) break;
                usleep(500 * 1000);
            }
            gNetState = 3;
        }).detach();
    }
    return true;
}

void networkShutdown() {
    std::lock_guard<std::mutex> lock(gNetMutex);
    if (gNetRefs > 0 && --gNetRefs == 0) {
        net_deinit();
        gNetState = 0;
    }
}

bool connectTcp(const std::string& host, uint16_t port, uint32_t timeoutMs, intptr_t& sock, std::string& error) {
    uint32_t waited = 0;
    while (gNetState == 1 && waited < kNetReadyTimeoutMs) {
        usleep(50 * 1000);
        waited += 50;
    }
    if (gNetState != 2) {
        error = "Wii network not available";
        return false;
    }
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof addr);
    addr.sin_len = sizeof addr;
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    {
        std::lock_guard<std::mutex> lock(gResolveMutex);
        hostent* he = net_gethostbyname(host.c_str());
        if (!he || he->h_addrtype != AF_INET || !he->h_addr_list || !he->h_addr_list[0]) {
            error = "DNS resolution failed for " + host;
            return false;
        }
        std::memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof addr.sin_addr);
    }
    s32 s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (s < 0) {
        error = "net_socket failed";
        return false;
    }
    (void)timeoutMs; // libogc's blocking connect has its own (IOS-side) timeout
    s32 rc = net_connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    if (rc < 0) {
        net_close(s);
        error = "TCP connect failed to " + host;
        return false;
    }
    // Switch to non-blocking mode for the polling I/O in WsClient.
    u32 flags = net_fcntl(s, F_GETFL, 0);
    net_fcntl(s, F_SETFL, flags | IOS_O_NONBLOCK);
    sock = static_cast<intptr_t>(s);
    return true;
}

int sockSend(intptr_t sock, const uint8_t* data, size_t len) {
    s32 n = net_send(static_cast<s32>(sock), data, static_cast<s32>(len), 0);
    if (n >= 0) return n;
    return isWouldBlock(n) ? kWouldBlock : kSockError;
}

int sockRecv(intptr_t sock, uint8_t* buf, size_t cap) {
    s32 n = net_recv(static_cast<s32>(sock), buf, static_cast<s32>(cap), 0);
    if (n >= 0) return n;
    return isWouldBlock(n) ? kWouldBlock : kSockError;
}

void sockClose(intptr_t sock) { net_close(static_cast<s32>(sock)); }

size_t gatherEntropy(uint8_t* out, size_t len) {
    // The Wii exposes no documented hardware RNG to homebrew. Best effort: CPU-timing jitter, the
    // console's unique ID and the time base. Games SHOULD add entropy from user input timing through
    // wiistero::crypto::addEntropy() (see docs/wii.md); this source only needs to be non-empty so that
    // mbedTLS can seed its DRBG, which then also mixes in everything added at runtime.
    static uint64_t counter = 0;
    uint64_t h = mixIn(0x57494953ull, gettime());
    u32 deviceId = 0;
    if (ES_GetDeviceID(&deviceId) >= 0) h = mixIn(h, deviceId);
    for (int i = 0; i < 1024; i++) {
        uint64_t a = gettime();
        volatile uint32_t spin = 0;
        for (int k = 0; k < 7 + (i & 15); k++) spin += static_cast<uint32_t>(a) * 2654435761u;
        uint64_t b = gettime();
        h = mixIn(h, (b - a) ^ (static_cast<uint64_t>(spin) << 17));
    }
    h = mixIn(h, ++counter);
    h = mixIn(h, reinterpret_cast<uintptr_t>(&h));
    size_t written = 0;
    while (written < len) {
        h = mixIn(h, written + gettime());
        for (int i = 0; i < 8 && written < len; i++) out[written++] = static_cast<uint8_t>(h >> (8 * i));
    }
    return written;
}

void sleepMs(uint32_t ms) { usleep(ms * 1000); }

std::string systemCaBundlePem() { return {}; } // no trust store on the Wii: supply TlsConfig::caBundlePem

} // namespace platform
} // namespace wiistero
