#include "util.hpp"

#include <chrono>
#include <cstring>

#include "crypto/crypto.hpp"

namespace wiistero {
namespace util {

namespace {
const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
}

std::string toBase64Url(const uint8_t* d, size_t n) {
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (d[i] << 16) | (d[i + 1] << 8) | d[i + 2];
        out.push_back(kB64[v >> 18]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
        out.push_back(kB64[v & 63]);
    }
    if (i + 1 == n) {
        uint32_t v = d[i] << 16;
        out.push_back(kB64[v >> 18]);
        out.push_back(kB64[(v >> 12) & 63]);
    } else if (i + 2 == n) {
        uint32_t v = (d[i] << 16) | (d[i + 1] << 8);
        out.push_back(kB64[v >> 18]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
    }
    return out;
}

bool fromBase64Url(std::string_view s, Bytes& out) {
    if (s.empty() || s.size() % 4 == 1) return false;
    int8_t map[256];
    std::memset(map, -1, sizeof map);
    for (int i = 0; i < 64; i++) map[static_cast<unsigned char>(kB64[i])] = static_cast<int8_t>(i);
    Bytes res;
    res.reserve(s.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        int8_t v = map[static_cast<unsigned char>(c)];
        if (v < 0) return false;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            res.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
        }
    }
    // Reject non-canonical trailing bits.
    if (toBase64Url(res) != s) return false;
    out = std::move(res);
    return true;
}

std::string toHex(const uint8_t* d, size_t n) {
    static const char* hex = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) {
        s.push_back(hex[d[i] >> 4]);
        s.push_back(hex[d[i] & 15]);
    }
    return s;
}

bool fromHex(std::string_view s, Bytes& out) {
    if (s.size() % 2) return false;
    Bytes res;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); i += 2) {
        int a = nib(s[i]), b = nib(s[i + 1]);
        if (a < 0 || b < 0) return false;
        res.push_back(static_cast<uint8_t>(a << 4 | b));
    }
    out = std::move(res);
    return true;
}

uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

int64_t unixSeconds() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string genId(size_t n) {
    static const char* alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    std::string out;
    out.reserve(n);
    uint8_t buf[64];
    while (out.size() < n) {
        crypto::randomBytes(buf, sizeof buf);
        for (size_t i = 0; i < sizeof buf && out.size() < n; i++) {
            if (buf[i] < 248) out.push_back(alphabet[buf[i] % 62]); // unbiased rejection sampling
        }
    }
    return out;
}

std::string randomUuid() {
    uint8_t b[16];
    crypto::randomBytes(b, 16);
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    std::string h = toHex(b, 16);
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

uint32_t hash32(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    h ^= h >> 16;
    h *= 2246822507u;
    h ^= h >> 13;
    h *= 3266489909u;
    return h ^ (h >> 16);
}

std::vector<std::string> shuffleSeeded(const std::vector<std::string>& xs, double seed) {
    std::vector<std::string> a = xs;
    uint32_t state = static_cast<uint32_t>(static_cast<int64_t>(seed));
    if (state == 0) state = 1;
    auto rnd = [&state]() -> double {
        state = state + 1831565813u;
        uint32_t t = (state ^ (state >> 15)) * (1u | state);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return static_cast<double>(t ^ (t >> 14)) / 4294967296.0;
    };
    size_t i = a.size();
    while (i) {
        size_t j = static_cast<size_t>(rnd() * static_cast<double>(i--));
        std::swap(a[i], a[j]);
    }
    return a;
}

bool constantTimeEquals(const uint8_t* a, const uint8_t* b, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
    return d == 0;
}

} // namespace util
} // namespace wiistero
