#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// The core's view of the platform: thin wrappers over the active wsp_platform table (include/wiistero/spi/platform.h),
// which is the platform module linked into the library or the one the host registered at run time.
// See docs/platform-development/README.md.
namespace wiistero {
namespace platform {

constexpr int kWouldBlock = -1;
constexpr int kSockError = -2;

/// Initializes the OS network stack. Idempotent.
bool networkInit();
void networkShutdown();

/// Resolves and connects (blocking; call from a helper thread). On success the socket is left
/// in non-blocking mode.
bool connectTcp(const std::string& host, uint16_t port, uint32_t timeoutMs, intptr_t& sock, std::string& error);

/// Non-blocking I/O. send/recv return >=0 on success (recv 0 = peer closed),
/// kWouldBlock when no progress is possible, or kSockError.
int sockSend(intptr_t sock, const uint8_t* data, size_t len);
int sockRecv(intptr_t sock, uint8_t* buf, size_t cap);
void sockClose(intptr_t sock);

/// Fills `out` with platform entropy where an OS source is not already provided to mbedTLS.
/// Returns the number of bytes written (possibly 0).
size_t gatherEntropy(uint8_t* out, size_t len);

void sleepMs(uint32_t ms);

/// Loads the platform root CA certificates as one PEM string (empty if unavailable).
std::string systemCaBundlePem();

} // namespace platform
} // namespace wiistero
