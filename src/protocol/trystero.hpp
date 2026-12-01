#pragma once

#include <string>
#include <vector>

#include "wiistero/types.hpp"

namespace wiistero {
namespace protocol {

// ---- Topics and signaling encryption (core/dist/crypto.mjs, strategy.mjs, utils.mjs) ----

constexpr const char* kLibName = "Trystero";

/// JSON.stringify of an array of strings (Trystero's topicPath).
std::string topicPath(const std::vector<std::string>& parts);
/// base64url(SHA-256(utf8(str))).
std::string hashTopic(const std::string& str);
/// '["Trystero","<appId>","<roomId>"]'
std::string rootTopicPlain(const std::string& appId, const std::string& roomId);
std::string rootTopic(const std::string& appId, const std::string& roomId);
/// Topic a peer subscribes to for direct signaling messages.
std::string peerTopic(const std::string& appId, const std::string& roomId, const std::string& peerId);

/// AES-256 room key. Without a password: SHA-256 of ["trystero:room-aes:v3", appId, roomId].
/// With a password: PBKDF2-SHA256(600000) -> HKDF-SHA256(info "trystero:room-aes:v3"). Slow with a password.
Bytes deriveRoomKey(const std::string& password, const std::string& appId, const std::string& roomId);

/// Additional authenticated data for signaling ciphertexts: "<type>|<peerId>|<offerId>".
std::string signalAad(const std::string& type, const std::string& peerId, const std::string& offerId);
/// base64url(iv(12) || ciphertext || tag).
std::string encryptSignal(const Bytes& key, const std::string& plaintext, const std::string& aad);
bool decryptSignal(const Bytes& key, const std::string& packed, const std::string& aad, std::string& plaintext);

// ---- Identity (core/dist/identity.mjs) ----

/// base62 of the low-order digits of a 256-bit hash, most significant first.
std::string encodeBase62(const Bytes& bytes, size_t length);
std::string compactPub(const Bytes& x, const Bytes& y);
bool parseCompactPub(const std::string& pub, Bytes& x, Bytes& y);
/// 20-character peer ID for an endpoint public key.
std::string peerIdFromPub(const std::string& compact);
/// 22-character user ID for a user public key.
std::string userIdFromPub(const std::string& compact);
bool isValidPeerId(const std::string& id);
bool isValidUserId(const std::string& id);

// ---- Handshake (core/dist/handshake.mjs) ----

/// Sorted, de-duplicated lowercase "a=fingerprint:" values of an SDP.
std::vector<std::string> extractDtlsFingerprints(const std::string& sdp);

} // namespace protocol
} // namespace wiistero
