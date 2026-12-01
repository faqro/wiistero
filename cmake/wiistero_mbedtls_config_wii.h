/* mbedTLS configuration for devkitPPC / libogc (Nintendo Wii). Includes the shared Wiistero config. */
#ifndef WIISTERO_MBEDTLS_CONFIG_WII_H
#define WIISTERO_MBEDTLS_CONFIG_WII_H

#include "wiistero_mbedtls_config.h"

/* No /dev/urandom, getrandom() or BCrypt on the console: Wiistero registers its own entropy source
 * (src/platform/wii/platform_wii.cpp) with the entropy collector. */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_NO_DEFAULT_ENTROPY_SOURCES

/* Networking, filesystem and timing helpers are provided by Wiistero's platform layer. */
#undef MBEDTLS_NET_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C

/* The Wii has ~88 MB of usable RAM: keep TLS buffers small. */
#undef MBEDTLS_SSL_MAX_CONTENT_LEN
#define MBEDTLS_SSL_MAX_CONTENT_LEN 8192

#endif
