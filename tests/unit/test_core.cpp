#include <mbedtls/pkcs5.h>

#include <string>
#include <vector>

#include "core/room_core.hpp"
#include "crypto/crypto.hpp"
#include "test.hpp"

namespace {
wiistero::Bytes referencePbkdf2(const std::string& password, const wiistero::Bytes& salt, uint32_t iterations, size_t outLen) {
    wiistero::Bytes out(outLen);
    int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, reinterpret_cast<const unsigned char*>(password.data()),
                                           password.size(), salt.data(), salt.size(), iterations,
                                           static_cast<uint32_t>(outLen), out.data());
    if (rc != 0) out.clear();
    return out;
}
} // namespace

// The library's PBKDF2 keeps the HMAC pad states between iterations; it must stay byte-identical to the generic algorithm
// for every password length (the key is hashed above 64 bytes), output length (blocks of 32 bytes) and iteration count.
TEST(pbkdf2_matches_the_generic_implementation) {
    const wiistero::Bytes salt = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const std::vector<std::string> passwords = {"", "p", "correct horse battery staple", std::string(64, 'k'),
                                                std::string(65, 'k'), std::string(200, 'x')};
    for (const auto& password : passwords) {
        for (uint32_t iterations : {1u, 2u, 1000u}) {
            for (size_t outLen : {size_t(16), size_t(32), size_t(33), size_t(64), size_t(70)}) {
                CHECK(wiistero::crypto::pbkdf2Sha256(password, salt, iterations, outLen) ==
                      referencePbkdf2(password, salt, iterations, outLen));
            }
        }
    }
    CHECK(wiistero::crypto::pbkdf2Sha256("pw", salt, 0, 32).empty());
}

// Tickers are copied only when the set changes: adding and removing them between passes must still take effect, and an idle
// pass must still run every ticker and every due timer exactly once.
TEST(engine_runs_tickers_and_timers_across_changes) {
    wiistero::detail::Engine engine(false);
    int a = 0, b = 0, fired = 0;
    uint64_t idA = engine.addTicker([&a] { a++; });
    engine.runOnce(0);
    CHECK(a == 1 && b == 0);
    uint64_t idB = engine.addTicker([&b] { b++; });
    engine.runOnce(0);
    CHECK(a == 2 && b == 1);
    engine.removeTicker(idA);
    engine.runOnce(0);
    CHECK(a == 2 && b == 2);
    engine.removeTicker(idB);
    engine.runOnce(0);
    CHECK(b == 2);

    uint64_t soon = engine.schedule(0, [&fired] { fired += 1; });
    uint64_t later = engine.schedule(3600 * 1000, [&fired] { fired += 100; });
    uint64_t cancelled = engine.schedule(0, [&fired] { fired += 10000; });
    engine.cancel(cancelled);
    engine.runOnce(0);
    CHECK(fired == 1);
    engine.runOnce(0);
    CHECK(fired == 1); // the due timer fires once
    engine.cancel(later);
    (void)soon;
    int posted = 0;
    engine.post([&posted] { posted++; });
    engine.runOnce(0);
    CHECK(posted == 1);
}
