#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "wiistero/types.hpp"

namespace wiistero {
namespace crypto {

void randomBytes(uint8_t* out, size_t len);
/// mbedTLS-style RNG callback backed by the shared CTR_DRBG (for TLS contexts).
int mbedRng(void* ctx, unsigned char* out, size_t len);
inline Bytes randomBytes(size_t len) {
    Bytes b(len);
    randomBytes(b.data(), len);
    return b;
}
/// Adds extra entropy (e.g. from game input timing), for platforms without a hardware RNG (see docs/platforms/README.md).
void addEntropy(const uint8_t* data, size_t len);

Bytes sha256(const uint8_t* data, size_t len);
inline Bytes sha256(std::string_view s) { return sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
inline Bytes sha256(const Bytes& b) { return sha256(b.data(), b.size()); }

Bytes hmacSha256(const Bytes& key, const uint8_t* data, size_t len);
Bytes hkdfSha256(const Bytes& ikm, const Bytes& salt, const Bytes& info, size_t outLen);
Bytes pbkdf2Sha256(std::string_view password, const Bytes& salt, uint32_t iterations, size_t outLen);

/// AES-256-GCM. Output/input is ciphertext || 16-byte tag (WebCrypto layout).
bool aesGcmEncrypt(const Bytes& key, const Bytes& iv, const Bytes* aad, const Bytes& plaintext, Bytes& out);
bool aesGcmDecrypt(const Bytes& key, const Bytes& iv, const Bytes* aad, const uint8_t* data, size_t len, Bytes& out);

/// ECDSA P-256. Public coordinates are 32-byte big-endian.
struct P256Key {
    Bytes d; ///< private scalar (empty for verify-only keys)
    Bytes x;
    Bytes y;
};
bool p256Generate(P256Key& out);
/// Derives the public key from a private scalar. Fails if d is not in [1, n-1].
bool p256FromPrivate(const Bytes& d, P256Key& out);
/// Validates that (x, y) is a point on the curve.
bool p256ValidatePublic(const Bytes& x, const Bytes& y);
/// 64-byte r||s (IEEE P1363), s normalized to the low half (matches Trystero's ecdsaSign).
Bytes p256Sign(const Bytes& d, const uint8_t* data, size_t len);
/// Rejects high-S signatures (matches Trystero's isLowSP256Signature gate).
bool p256Verify(const Bytes& x, const Bytes& y, const Bytes& sig, const uint8_t* data, size_t len);

/// BIP-340 Schnorr over secp256k1 (Nostr event signatures).
struct SchnorrKey {
    Bytes secret; ///< 32 bytes
    Bytes pub;    ///< 32-byte x-only public key
};
bool schnorrKeygen(SchnorrKey& out);
Bytes schnorrSign(const SchnorrKey& key, const Bytes& msg32);
bool schnorrVerify(const Bytes& pub, const Bytes& msg32, const Bytes& sig);

} // namespace crypto
} // namespace wiistero
