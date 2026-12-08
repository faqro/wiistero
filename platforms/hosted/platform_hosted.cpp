// Hosted platform: Windows, macOS, Linux and other POSIX hosts, on every CPU architecture.
//
// The operating-system specific parts are in their own files, chosen by platform.cmake:
//   net_win32.cpp / net_posix.cpp                sockets
//   trust_win32.cpp / trust_macos.cpp / trust_posix.cpp   the root certificates
#include "wiistero/spi/platform_cxx.hpp"

#include <chrono>
#include <thread>

namespace wiistero_spi {

size_t gatherEntropy(uint8_t*, size_t) { return 0; } // mbedTLS already uses the OS CSPRNG here

void sleepMs(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

} // namespace wiistero_spi

WIISTERO_SPI_DEFINE_PLATFORM("hosted")
