// Core microbenchmarks (docs/guides/tuning.md). Build with -DWIISTERO_BUILD_BENCH=ON and run wiistero_bench.
//
// Each number answers one question about an optimization, so a change can be measured before and after:
//   pbkdf2          how long a Trystero password-room key derivation takes (600 000 iterations) with the library's code
//                   and, for reference, with mbedTLS's generic PBKDF2
//   engine idle     time and heap allocations of one Engine::runOnce() pass with nothing to do (the worker runs it at least
//                   every 5 ms, forever, on every platform)
#include <mbedtls/pkcs5.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>

#include "core/room_core.hpp"
#include "crypto/crypto.hpp"

namespace {
std::atomic<unsigned long long> gAllocations{0};
}

void* operator new(std::size_t n) {
    gAllocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

using Clock = std::chrono::steady_clock;

static double secondsSince(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

static void benchPbkdf2() {
    const wiistero::Bytes salt(16, 0x5a);
    const uint32_t iterations = 600000;

    auto t0 = Clock::now();
    wiistero::Bytes ours = wiistero::crypto::pbkdf2Sha256("correct horse battery staple", salt, iterations, 32);
    double oursSeconds = secondsSince(t0);

    wiistero::Bytes reference(32);
    const char* password = "correct horse battery staple";
    t0 = Clock::now();
    mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, reinterpret_cast<const unsigned char*>(password), 28, salt.data(),
                                  salt.size(), iterations, 32, reference.data());
    double referenceSeconds = secondsSince(t0);

    std::printf("pbkdf2  %u iterations: library %.3f s, mbedTLS generic %.3f s (%.2fx), outputs %s\n", iterations,
                oursSeconds, referenceSeconds, referenceSeconds / oursSeconds, ours == reference ? "equal" : "DIFFERENT");
}

static void benchEngineIdle() {
    wiistero::detail::Engine engine(false);
    int tickCount = 0;
    for (int i = 0; i < 4; i++) engine.addTicker([&tickCount] { tickCount++; });
    for (int i = 0; i < 6; i++) engine.schedule(3600 * 1000, [] {}); // pending timers that never fire
    const int passes = 200000;
    engine.runOnce(0); // warm up
    unsigned long long before = gAllocations.load();
    auto t0 = Clock::now();
    for (int i = 0; i < passes; i++) engine.runOnce(0);
    double seconds = secondsSince(t0);
    unsigned long long allocations = gAllocations.load() - before;
    std::printf("engine idle  %d passes (4 tickers, 6 timers): %.0f ns/pass, %.2f allocations/pass\n", passes,
                seconds * 1e9 / passes, static_cast<double>(allocations) / passes);
}

int main() {
    benchPbkdf2();
    benchEngineIdle();
    return 0;
}
