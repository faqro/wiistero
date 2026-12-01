#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "wiistero/types.hpp"

namespace wiistero {
namespace util {

std::string toBase64Url(const uint8_t* data, size_t len);
inline std::string toBase64Url(const Bytes& b) { return toBase64Url(b.data(), b.size()); }
/// Strict, canonical base64url decode (no padding, alphabet A-Za-z0-9_-). Matches the checks
/// Trystero applies (decode then re-encode must reproduce the input).
bool fromBase64Url(std::string_view s, Bytes& out);

std::string toHex(const uint8_t* data, size_t len);
inline std::string toHex(const Bytes& b) { return toHex(b.data(), b.size()); }
bool fromHex(std::string_view s, Bytes& out);

inline Bytes toBytes(std::string_view s) { return Bytes(s.begin(), s.end()); }
inline std::string toString(const uint8_t* d, size_t n) { return std::string(reinterpret_cast<const char*>(d), n); }

/// Monotonic milliseconds.
uint64_t nowMs();
/// Unix time in seconds.
int64_t unixSeconds();

/// Random base62 identifier of `n` characters (Trystero's genId).
std::string genId(size_t n);
/// Random UUID v4 (crypto.randomUUID()).
std::string randomUuid();

/// Trystero's FNV-1a based 32-bit string hash used for relay selection.
uint32_t hash32(const std::string& s);
/// Seeded deterministic shuffle identical to Trystero's `shuffle`.
std::vector<std::string> shuffleSeeded(const std::vector<std::string>& xs, double seed);

bool constantTimeEquals(const uint8_t* a, const uint8_t* b, size_t n);

} // namespace util
} // namespace wiistero
