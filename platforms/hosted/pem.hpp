#pragma once

// Helpers shared by the hosted module's trust-store providers (and the UWP module's): certificate DER to PEM, and reading
// the first readable bundle file from a list of well-known locations.
#include <cstdint>
#include <cstdio>
#include <string>

namespace wiistero_spi {

/// Appends one certificate (DER) to `pem` as a PEM block.
inline void appendPemCertificate(std::string& pem, const uint8_t* der, size_t n) {
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    pem += "-----BEGIN CERTIFICATE-----\n";
    std::string line;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = static_cast<uint32_t>(der[i]) << 16;
        if (i + 1 < n) v |= static_cast<uint32_t>(der[i + 1]) << 8;
        if (i + 2 < n) v |= der[i + 2];
        line.push_back(b64[(v >> 18) & 63]);
        line.push_back(b64[(v >> 12) & 63]);
        line.push_back(i + 1 < n ? b64[(v >> 6) & 63] : '=');
        line.push_back(i + 2 < n ? b64[v & 63] : '=');
        if (line.size() == 64) {
            pem += line + "\n";
            line.clear();
        }
    }
    if (!line.empty()) pem += line + "\n";
    pem += "-----END CERTIFICATE-----\n";
}

/// The contents of the first non-empty file among `paths` (empty when none can be read).
inline std::string readFirstFile(const char* const* paths, size_t count) {
    for (size_t i = 0; i < count; i++) {
        FILE* f = std::fopen(paths[i], "rb");
        if (!f) continue;
        std::string out;
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
        std::fclose(f);
        if (!out.empty()) return out;
    }
    return {};
}

} // namespace wiistero_spi
