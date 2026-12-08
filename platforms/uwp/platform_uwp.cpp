// UWP platform: Windows apps running in an AppContainer (Universal Windows Platform: Xbox, desktop, HoloLens, Surface Hub).
//
// Winsock is available to UWP apps, so the networking is the hosted module's net_win32.cpp. What differs is the trust store
// (trust_uwp.cpp) and that nothing here can be run outside a packaged app, which is why the module is not host-runnable.
#include "wiistero/spi/platform_cxx.hpp"

#include <chrono>
#include <thread>

namespace wiistero_spi {

size_t gatherEntropy(uint8_t*, size_t) { return 0; } // mbedTLS uses BCryptGenRandom, which UWP allows

void sleepMs(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

} // namespace wiistero_spi

WIISTERO_SPI_DEFINE_PLATFORM("uwp")
