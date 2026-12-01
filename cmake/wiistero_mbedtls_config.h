/* mbedTLS user configuration shared by Wiistero and libdatachannel. */
#ifndef WIISTERO_MBEDTLS_CONFIG_H
#define WIISTERO_MBEDTLS_CONFIG_H

/* libdatachannel negotiates DTLS-SRTP profiles even for data-channel-only sessions. */
#define MBEDTLS_SSL_DTLS_SRTP
/* Trystero 0.27 signs with ECDSA P-256; Nostr events use BIP-340 over secp256k1. */
#define MBEDTLS_ECP_DP_SECP256K1_ENABLED
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
/* Smaller footprint for consoles. */
#define MBEDTLS_SSL_MAX_CONTENT_LEN 16384

#endif
