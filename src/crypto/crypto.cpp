#include "crypto/crypto.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <mutex>

#include <mbedtls/aes.h>
#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/gcm.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>

#include "platform/platform.hpp"
#include "wiistero/spi/platform.h"

namespace wiistero {
namespace crypto {

namespace {

int platformEntropySource(void*, unsigned char* out, size_t len, size_t* olen) {
    *olen = platform::gatherEntropy(out, len);
    return 0;
}

struct Rng {
    std::mutex mutex;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    bool ready = false;

    Rng() {
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        // Platforms without an OS entropy source (some consoles) provide their own; on desktop mbedTLS's built-in
        // source is used and this one is skipped (a source that yields nothing would stall seeding).
        uint8_t probe[16];
        if (platform::gatherEntropy(probe, sizeof probe) > 0)
            mbedtls_entropy_add_source(&entropy, platformEntropySource, nullptr, 16, MBEDTLS_ENTROPY_SOURCE_STRONG);
        const char* pers = "wiistero";
        ready = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                      reinterpret_cast<const unsigned char*>(pers), std::strlen(pers)) == 0;
        if (!ready) {
            // Running with an unseeded DRBG would silently produce predictable keys.
            std::fprintf(stderr, "wiistero: entropy initialization failed; refusing to continue\n");
            std::abort();
        }
    }
};

Rng& rng() {
    static Rng r;
    return r;
}

int rngCallback(void*, unsigned char* out, size_t len) {
    Rng& r = rng();
    std::lock_guard<std::mutex> lock(r.mutex);
    return mbedtls_ctr_drbg_random(&r.drbg, out, len);
}

struct Mpi {
    mbedtls_mpi v;
    Mpi() { mbedtls_mpi_init(&v); }
    ~Mpi() { mbedtls_mpi_free(&v); }
    Mpi(const Mpi&) = delete;
    Mpi& operator=(const Mpi&) = delete;
};

struct Point {
    mbedtls_ecp_point v;
    Point() { mbedtls_ecp_point_init(&v); }
    ~Point() { mbedtls_ecp_point_free(&v); }
    Point(const Point&) = delete;
    Point& operator=(const Point&) = delete;
};

struct Group {
    mbedtls_ecp_group v;
    bool ok;
    explicit Group(mbedtls_ecp_group_id id) {
        mbedtls_ecp_group_init(&v);
        ok = mbedtls_ecp_group_load(&v, id) == 0;
    }
    ~Group() { mbedtls_ecp_group_free(&v); }
    Group(const Group&) = delete;
    Group& operator=(const Group&) = delete;
};

Bytes mpiBytes(const mbedtls_mpi* m, size_t len = 32) {
    Bytes b(len);
    mbedtls_mpi_write_binary(m, b.data(), len);
    return b;
}

bool mpiFrom(mbedtls_mpi* m, const Bytes& b) { return mbedtls_mpi_read_binary(m, b.data(), b.size()) == 0; }

} // namespace

int mbedRng(void* ctx, unsigned char* out, size_t len) { return rngCallback(ctx, out, len); }

void randomBytes(uint8_t* out, size_t len) {
    if (len == 0) return;
    if (rngCallback(nullptr, out, len) != 0) {
        // Entropy failure is unrecoverable for a cryptographic library.
        std::abort();
    }
}

void addEntropy(const uint8_t* data, size_t len) {
    Rng& r = rng();
    std::lock_guard<std::mutex> lock(r.mutex);
    mbedtls_ctr_drbg_update(&r.drbg, data, len);
}

Bytes sha256(const uint8_t* data, size_t len) {
    Bytes out(32);
    mbedtls_sha256(data, len, out.data(), 0);
    return out;
}

Bytes hmacSha256(const Bytes& key, const uint8_t* data, size_t len) {
    Bytes out(32);
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key.data(), key.size(), data, len, out.data());
    return out;
}

Bytes hkdfSha256(const Bytes& ikm, const Bytes& salt, const Bytes& info, size_t outLen) {
    Bytes out(outLen);
    const unsigned char dummy = 0;
    int rc = mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), salt.empty() ? &dummy : salt.data(),
                          salt.size(), ikm.data(), ikm.size(), info.empty() ? &dummy : info.data(), info.size(),
                          out.data(), outLen);
    if (rc != 0) out.clear();
    return out;
}

Bytes pbkdf2Sha256(std::string_view password, const Bytes& salt, uint32_t iterations, size_t outLen) {
    // PBKDF2-HMAC-SHA256 with the HMAC key schedule done once: the inner and outer hash states after the 64-byte ipad / opad
    // blocks are computed once and cloned for every iteration, so an iteration costs two SHA-256 compressions instead of the
    // four that a generic HMAC call (which restarts and re-hashes the pads) needs. Output is identical (RFC 8018).
    Bytes out(outLen);
    if (iterations == 0 || outLen == 0) return {};
    uint8_t key[64] = {0};
    if (password.size() > sizeof key) {
        mbedtls_sha256(reinterpret_cast<const unsigned char*>(password.data()), password.size(), key, 0);
    } else {
        std::memcpy(key, password.data(), password.size());
    }
    uint8_t ipad[64], opad[64];
    for (size_t i = 0; i < sizeof key; i++) {
        ipad[i] = key[i] ^ 0x36;
        opad[i] = key[i] ^ 0x5c;
    }

    mbedtls_sha256_context inner, outer, work;
    mbedtls_sha256_init(&inner);
    mbedtls_sha256_init(&outer);
    mbedtls_sha256_init(&work);
    bool ok = mbedtls_sha256_starts(&inner, 0) == 0 && mbedtls_sha256_update(&inner, ipad, sizeof ipad) == 0 &&
              mbedtls_sha256_starts(&outer, 0) == 0 && mbedtls_sha256_update(&outer, opad, sizeof opad) == 0;

    // One HMAC of `len` bytes (continuing from the pad states) into mac; mac may alias data.
    auto hmac = [&](const uint8_t* data, size_t len, uint8_t mac[32]) {
        uint8_t innerHash[32];
        mbedtls_sha256_clone(&work, &inner);
        if (mbedtls_sha256_update(&work, data, len) != 0) return false;
        if (mbedtls_sha256_finish(&work, innerHash) != 0) return false;
        mbedtls_sha256_clone(&work, &outer);
        if (mbedtls_sha256_update(&work, innerHash, sizeof innerHash) != 0) return false;
        return mbedtls_sha256_finish(&work, mac) == 0;
    };

    for (uint32_t block = 1; ok && (block - 1) * 32 < outLen; block++) {
        const uint8_t counter[4] = {static_cast<uint8_t>(block >> 24), static_cast<uint8_t>(block >> 16),
                                    static_cast<uint8_t>(block >> 8), static_cast<uint8_t>(block)};
        uint8_t u[32], t[32];
        // U1 = HMAC(password, salt || INT_32_BE(block))
        Bytes saltAndCounter(salt);
        saltAndCounter.insert(saltAndCounter.end(), counter, counter + 4);
        ok = hmac(saltAndCounter.data(), saltAndCounter.size(), u);
        std::memcpy(t, u, sizeof t);
        for (uint32_t i = 1; ok && i < iterations; i++) {
            ok = hmac(u, sizeof u, u);
            for (size_t k = 0; k < sizeof t; k++) t[k] ^= u[k];
        }
        if (ok) {
            size_t offset = (block - 1) * 32;
            std::memcpy(out.data() + offset, t, std::min<size_t>(32, outLen - offset));
        }
    }
    mbedtls_sha256_free(&inner);
    mbedtls_sha256_free(&outer);
    mbedtls_sha256_free(&work);
    if (!ok) out.clear();
    return out;
}

bool aesGcmEncrypt(const Bytes& key, const Bytes& iv, const Bytes* aad, const Bytes& plaintext, Bytes& out) {
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    bool ok = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key.data(), static_cast<unsigned>(key.size() * 8)) == 0;
    out.assign(plaintext.size() + 16, 0);
    if (ok) {
        const unsigned char dummy = 0;
        ok = mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, plaintext.size(), iv.data(), iv.size(),
                                       aad && !aad->empty() ? aad->data() : &dummy, aad ? aad->size() : 0,
                                       plaintext.empty() ? &dummy : plaintext.data(), out.data(), 16,
                                       out.data() + plaintext.size()) == 0;
    }
    mbedtls_gcm_free(&ctx);
    if (!ok) out.clear();
    return ok;
}

bool aesGcmDecrypt(const Bytes& key, const Bytes& iv, const Bytes* aad, const uint8_t* data, size_t len, Bytes& out) {
    if (len < 16) return false;
    size_t ctLen = len - 16;
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    bool ok = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key.data(), static_cast<unsigned>(key.size() * 8)) == 0;
    Bytes plain(ctLen);
    if (ok) {
        const unsigned char dummy = 0;
        ok = mbedtls_gcm_auth_decrypt(&ctx, ctLen, iv.data(), iv.size(), aad && !aad->empty() ? aad->data() : &dummy,
                                      aad ? aad->size() : 0, data + ctLen, 16, ctLen ? data : &dummy,
                                      ctLen ? plain.data() : const_cast<unsigned char*>(&dummy)) == 0;
    }
    mbedtls_gcm_free(&ctx);
    if (!ok) return false;
    out = std::move(plain);
    return true;
}

bool p256FromPrivate(const Bytes& d, P256Key& out) {
    Group grp(MBEDTLS_ECP_DP_SECP256R1);
    if (!grp.ok || d.size() != 32) return false;
    Mpi dm;
    Point q;
    if (!mpiFrom(&dm.v, d)) return false;
    if (mbedtls_ecp_check_privkey(&grp.v, &dm.v) != 0) return false;
    if (mbedtls_ecp_mul(&grp.v, &q.v, &dm.v, &grp.v.G, rngCallback, nullptr) != 0) return false;
    out.d = d;
    out.x = mpiBytes(&q.v.MBEDTLS_PRIVATE(X));
    out.y = mpiBytes(&q.v.MBEDTLS_PRIVATE(Y));
    return true;
}

bool p256Generate(P256Key& out) {
    Group grp(MBEDTLS_ECP_DP_SECP256R1);
    if (!grp.ok) return false;
    Mpi dm;
    if (mbedtls_ecp_gen_privkey(&grp.v, &dm.v, rngCallback, nullptr) != 0) return false;
    return p256FromPrivate(mpiBytes(&dm.v), out);
}

bool p256ValidatePublic(const Bytes& x, const Bytes& y) {
    Group grp(MBEDTLS_ECP_DP_SECP256R1);
    if (!grp.ok || x.size() != 32 || y.size() != 32) return false;
    Point q;
    if (!mpiFrom(&q.v.MBEDTLS_PRIVATE(X), x) || !mpiFrom(&q.v.MBEDTLS_PRIVATE(Y), y)) return false;
    mbedtls_mpi_lset(&q.v.MBEDTLS_PRIVATE(Z), 1);
    return mbedtls_ecp_check_pubkey(&grp.v, &q.v) == 0;
}

Bytes p256Sign(const Bytes& d, const uint8_t* data, size_t len) {
    Group grp(MBEDTLS_ECP_DP_SECP256R1);
    if (!grp.ok) return {};
    Mpi dm, r, s, half;
    if (!mpiFrom(&dm.v, d)) return {};
    Bytes hash = sha256(data, len);
    if (mbedtls_ecdsa_sign(&grp.v, &r.v, &s.v, &dm.v, hash.data(), hash.size(), rngCallback, nullptr) != 0) return {};
    mbedtls_mpi_copy(&half.v, &grp.v.N);
    mbedtls_mpi_shift_r(&half.v, 1);
    if (mbedtls_mpi_cmp_mpi(&s.v, &half.v) > 0) {
        Mpi ns;
        mbedtls_mpi_sub_mpi(&ns.v, &grp.v.N, &s.v);
        mbedtls_mpi_copy(&s.v, &ns.v);
    }
    Bytes sig = mpiBytes(&r.v);
    Bytes sb = mpiBytes(&s.v);
    sig.insert(sig.end(), sb.begin(), sb.end());
    return sig;
}

bool p256Verify(const Bytes& x, const Bytes& y, const Bytes& sig, const uint8_t* data, size_t len) {
    if (sig.size() != 64) return false;
    Group grp(MBEDTLS_ECP_DP_SECP256R1);
    if (!grp.ok) return false;
    Mpi r, s, half;
    Point q;
    if (mbedtls_mpi_read_binary(&r.v, sig.data(), 32) != 0 || mbedtls_mpi_read_binary(&s.v, sig.data() + 32, 32) != 0)
        return false;
    mbedtls_mpi_copy(&half.v, &grp.v.N);
    mbedtls_mpi_shift_r(&half.v, 1);
    if (mbedtls_mpi_cmp_int(&r.v, 0) <= 0 || mbedtls_mpi_cmp_mpi(&r.v, &grp.v.N) >= 0) return false;
    if (mbedtls_mpi_cmp_int(&s.v, 0) <= 0 || mbedtls_mpi_cmp_mpi(&s.v, &half.v) > 0) return false;
    if (!mpiFrom(&q.v.MBEDTLS_PRIVATE(X), x) || !mpiFrom(&q.v.MBEDTLS_PRIVATE(Y), y)) return false;
    mbedtls_mpi_lset(&q.v.MBEDTLS_PRIVATE(Z), 1);
    if (mbedtls_ecp_check_pubkey(&grp.v, &q.v) != 0) return false;
    Bytes hash = sha256(data, len);
    return mbedtls_ecdsa_verify(&grp.v, hash.data(), hash.size(), &q.v, &r.v, &s.v) == 0;
}

namespace {
Bytes taggedHash(const char* tag, const Bytes& a, const Bytes& b, const Bytes& c) {
    Bytes th = sha256(std::string_view(tag));
    Bytes buf;
    buf.insert(buf.end(), th.begin(), th.end());
    buf.insert(buf.end(), th.begin(), th.end());
    buf.insert(buf.end(), a.begin(), a.end());
    buf.insert(buf.end(), b.begin(), b.end());
    buf.insert(buf.end(), c.begin(), c.end());
    return sha256(buf);
}
} // namespace

bool schnorrKeygen(SchnorrKey& out) {
    Group grp(MBEDTLS_ECP_DP_SECP256K1);
    if (!grp.ok) return false;
    Mpi d;
    Point p;
    if (mbedtls_ecp_gen_privkey(&grp.v, &d.v, rngCallback, nullptr) != 0) return false;
    if (mbedtls_ecp_mul(&grp.v, &p.v, &d.v, &grp.v.G, rngCallback, nullptr) != 0) return false;
    out.secret = mpiBytes(&d.v);
    out.pub = mpiBytes(&p.v.MBEDTLS_PRIVATE(X));
    return true;
}

Bytes schnorrSign(const SchnorrKey& key, const Bytes& msg32) {
    Group grp(MBEDTLS_ECP_DP_SECP256K1);
    if (!grp.ok || key.secret.size() != 32 || msg32.size() != 32) return {};
    Mpi d, k, e, s, tmp;
    Point p, r;
    if (!mpiFrom(&d.v, key.secret)) return {};
    if (mbedtls_ecp_mul(&grp.v, &p.v, &d.v, &grp.v.G, rngCallback, nullptr) != 0) return {};
    if (mbedtls_mpi_get_bit(&p.v.MBEDTLS_PRIVATE(Y), 0)) {
        mbedtls_mpi_sub_mpi(&tmp.v, &grp.v.N, &d.v);
        mbedtls_mpi_copy(&d.v, &tmp.v);
    }
    Bytes px = mpiBytes(&p.v.MBEDTLS_PRIVATE(X));
    if (mbedtls_ecp_gen_privkey(&grp.v, &k.v, rngCallback, nullptr) != 0) return {};
    if (mbedtls_ecp_mul(&grp.v, &r.v, &k.v, &grp.v.G, rngCallback, nullptr) != 0) return {};
    if (mbedtls_mpi_get_bit(&r.v.MBEDTLS_PRIVATE(Y), 0)) {
        mbedtls_mpi_sub_mpi(&tmp.v, &grp.v.N, &k.v);
        mbedtls_mpi_copy(&k.v, &tmp.v);
    }
    Bytes rx = mpiBytes(&r.v.MBEDTLS_PRIVATE(X));
    Bytes eh = taggedHash("BIP0340/challenge", rx, px, msg32);
    if (!mpiFrom(&e.v, eh)) return {};
    mbedtls_mpi_mod_mpi(&e.v, &e.v, &grp.v.N);
    // s = (k + e*d) mod n
    mbedtls_mpi_mul_mpi(&tmp.v, &e.v, &d.v);
    mbedtls_mpi_add_mpi(&tmp.v, &tmp.v, &k.v);
    mbedtls_mpi_mod_mpi(&s.v, &tmp.v, &grp.v.N);
    Bytes sig = rx;
    Bytes sb = mpiBytes(&s.v);
    sig.insert(sig.end(), sb.begin(), sb.end());
    return sig;
}

bool schnorrVerify(const Bytes& pub, const Bytes& msg32, const Bytes& sig) {
    Group grp(MBEDTLS_ECP_DP_SECP256K1);
    if (!grp.ok || pub.size() != 32 || msg32.size() != 32 || sig.size() != 64) return false;
    Mpi px, rx, s, e, ne, y2, y, t;
    Point P, R, sG, eP, res;
    if (!mpiFrom(&px.v, pub)) return false;
    // lift_x: y = sqrt(x^3 + 7) with even y
    if (mbedtls_mpi_cmp_mpi(&px.v, &grp.v.P) >= 0) return false;
    if (mbedtls_mpi_mul_mpi(&t.v, &px.v, &px.v) || mbedtls_mpi_mod_mpi(&t.v, &t.v, &grp.v.P)) return false;
    if (mbedtls_mpi_mul_mpi(&y2.v, &t.v, &px.v) || mbedtls_mpi_add_int(&y2.v, &y2.v, 7) ||
        mbedtls_mpi_mod_mpi(&y2.v, &y2.v, &grp.v.P))
        return false;
    // exponent (p+1)/4
    Mpi ex;
    mbedtls_mpi_add_int(&ex.v, &grp.v.P, 1);
    mbedtls_mpi_shift_r(&ex.v, 2);
    if (mbedtls_mpi_exp_mod(&y.v, &y2.v, &ex.v, &grp.v.P, nullptr)) return false;
    mbedtls_mpi_mul_mpi(&t.v, &y.v, &y.v);
    mbedtls_mpi_mod_mpi(&t.v, &t.v, &grp.v.P);
    if (mbedtls_mpi_cmp_mpi(&t.v, &y2.v) != 0) return false;
    if (mbedtls_mpi_get_bit(&y.v, 0)) {
        mbedtls_mpi_sub_mpi(&t.v, &grp.v.P, &y.v);
        mbedtls_mpi_copy(&y.v, &t.v);
    }
    mbedtls_mpi_copy(&P.v.MBEDTLS_PRIVATE(X), &px.v);
    mbedtls_mpi_copy(&P.v.MBEDTLS_PRIVATE(Y), &y.v);
    mbedtls_mpi_lset(&P.v.MBEDTLS_PRIVATE(Z), 1);
    Bytes rxb(sig.begin(), sig.begin() + 32), sb(sig.begin() + 32, sig.end());
    if (!mpiFrom(&rx.v, rxb) || !mpiFrom(&s.v, sb)) return false;
    if (mbedtls_mpi_cmp_mpi(&rx.v, &grp.v.P) >= 0 || mbedtls_mpi_cmp_mpi(&s.v, &grp.v.N) >= 0) return false;
    Bytes eh = taggedHash("BIP0340/challenge", rxb, pub, msg32);
    if (!mpiFrom(&e.v, eh)) return false;
    mbedtls_mpi_mod_mpi(&e.v, &e.v, &grp.v.N);
    // R = s*G - e*P  ->  s*G + (n-e)*P
    mbedtls_mpi_sub_mpi(&ne.v, &grp.v.N, &e.v);
    mbedtls_mpi_mod_mpi(&ne.v, &ne.v, &grp.v.N);
    if (mbedtls_ecp_muladd(&grp.v, &res.v, &s.v, &grp.v.G, &ne.v, &P.v) != 0) return false;
    if (mbedtls_ecp_is_zero(&res.v)) return false;
    if (mbedtls_mpi_get_bit(&res.v.MBEDTLS_PRIVATE(Y), 0)) return false;
    return mbedtls_mpi_cmp_mpi(&res.v.MBEDTLS_PRIVATE(X), &rx.v) == 0;
}

} // namespace crypto
} // namespace wiistero

extern "C" void wsp_core_random(void* buf, size_t len) { wiistero::crypto::randomBytes(static_cast<uint8_t*>(buf), len); }
