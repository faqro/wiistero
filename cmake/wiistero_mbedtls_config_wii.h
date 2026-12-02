/* mbedTLS configuration for devkitPPC / libogc (Nintendo Wii). Includes the shared Wiistero config. */
#ifndef WIISTERO_MBEDTLS_CONFIG_WII_H
#define WIISTERO_MBEDTLS_CONFIG_WII_H

#include "wiistero_mbedtls_config.h"

/* No /dev/urandom, getrandom() or BCrypt on the console: Wiistero registers its own entropy source
 * (src/platform/wii/platform_wii.cpp) with the entropy collector. */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_NO_DEFAULT_ENTROPY_SOURCES

/* newlib/libogc define no POSIX monotonic clock: mbedtls_ms_time() comes from platform_wii.cpp. */
#define MBEDTLS_PLATFORM_MS_TIME_ALT

/* Random numbers requested through PSA Crypto (libdatachannel's DTLS and TLS 1.3 call psa_crypto_init()) come from
 * Wiistero's own CSPRNG: mbedtls_psa_external_get_random() in platform_wii.cpp. It mixes console jitter with
 * anything the game feeds to wiistero::addEntropy(). */
#define MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG

/* Networking, filesystem and timing helpers are provided by Wiistero's platform layer. */
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C

/* The Wii has ~88 MB of usable RAM: keep TLS buffers small. */
#undef MBEDTLS_SSL_MAX_CONTENT_LEN
#define MBEDTLS_SSL_MAX_CONTENT_LEN 8192

#endif
