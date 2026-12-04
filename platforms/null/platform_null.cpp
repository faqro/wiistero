// Null platform: no network at all. For builds and tests that must not touch the OS network stack (unit tests,
// simulation, the CI job that proves core builds and passes its tests with no real platform linked).
// It runs on a host: threads and mbedTLS's OS entropy source are still available.
#include <chrono>
#include <cstdio>
#include <thread>

#include "wiistero/spi/platform_cxx.hpp"

namespace wiistero_spi {

bool networkInit() { return true; }
void networkShutdown() {}

bool connectTcp(const std::string& host, uint16_t, uint32_t, intptr_t&, std::string& error) {
    error = "the null platform has no network (" + host + ")";
    return false;
}

int sockSend(intptr_t, const uint8_t*, size_t) { return kSockError; }
int sockRecv(intptr_t, uint8_t*, size_t) { return kSockError; }
void sockClose(intptr_t) {}

size_t gatherEntropy(uint8_t*, size_t) { return 0; }

void sleepMs(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

std::string systemCaBundlePem() { return {}; }

} // namespace wiistero_spi

WIISTERO_SPI_DEFINE_PLATFORM("null")
