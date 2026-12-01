#include "protocol/trystero.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

#include "crypto/crypto.hpp"
#include "utils/util.hpp"
#include "wiistero/json.hpp"

namespace wiistero {
namespace protocol {

std::string topicPath(const std::vector<std::string>& parts) {
    Json a = Json::array();
    for (const auto& p : parts) a.push(Json(p));
    return a.dump();
}

std::string hashTopic(const std::string& str) { return util::toBase64Url(crypto::sha256(str)); }

std::string rootTopicPlain(const std::string& appId, const std::string& roomId) {
    return topicPath({kLibName, appId, roomId});
}

std::string rootTopic(const std::string& appId, const std::string& roomId) {
    return hashTopic(rootTopicPlain(appId, roomId));
}

std::string peerTopic(const std::string& appId, const std::string& roomId, const std::string& peerId) {
    return hashTopic(topicPath({rootTopicPlain(appId, roomId), peerId}));
}

Bytes deriveRoomKey(const std::string& password, const std::string& appId, const std::string& roomId) {
    if (password.empty()) {
        return crypto::sha256(topicPath({"trystero:room-aes:v3", appId, roomId}));
    }
    Bytes salt = crypto::sha256(topicPath({"trystero:pbkdf2-master:v3", appId, roomId}));
    Bytes master = crypto::pbkdf2Sha256(password, salt, 600000, 32);
    if (master.empty()) return {};
    Bytes zeroSalt(32, 0);
    Bytes info = util::toBytes("trystero:room-aes:v3");
    Bytes key = crypto::hkdfSha256(master, zeroSalt, info, 32);
    std::fill(master.begin(), master.end(), 0);
    return key;
}

std::string signalAad(const std::string& type, const std::string& peerId, const std::string& offerId) {
    return type + "|" + peerId + "|" + offerId;
}

std::string encryptSignal(const Bytes& key, const std::string& plaintext, const std::string& aad) {
    Bytes iv = crypto::randomBytes(12);
    Bytes aadBytes = util::toBytes(aad);
    Bytes ct;
    if (!crypto::aesGcmEncrypt(key, iv, &aadBytes, util::toBytes(plaintext), ct)) return {};
    Bytes packed = iv;
    packed.insert(packed.end(), ct.begin(), ct.end());
    return util::toBase64Url(packed);
}

bool decryptSignal(const Bytes& key, const std::string& packed, const std::string& aad, std::string& plaintext) {
    Bytes raw;
    if (!util::fromBase64Url(packed, raw) || raw.size() < 28) return false;
    Bytes iv(raw.begin(), raw.begin() + 12);
    Bytes aadBytes = util::toBytes(aad);
    Bytes out;
    if (!crypto::aesGcmDecrypt(key, iv, &aadBytes, raw.data() + 12, raw.size() - 12, out)) return false;
    plaintext.assign(reinterpret_cast<const char*>(out.data()), out.size());
    return true;
}

std::string encodeBase62(const Bytes& bytes, size_t length) {
    static const char* alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    Bytes n = bytes;
    std::string out(length, '0');
    for (size_t i = 0; i < length; i++) {
        uint32_t rem = 0;
        for (auto& b : n) {
            uint32_t cur = (rem << 8) | b;
            b = static_cast<uint8_t>(cur / 62);
            rem = cur % 62;
        }
        out[length - 1 - i] = alphabet[rem];
    }
    return out;
}

std::string compactPub(const Bytes& x, const Bytes& y) { return util::toBase64Url(x) + "." + util::toBase64Url(y); }

bool parseCompactPub(const std::string& pub, Bytes& x, Bytes& y) {
    if (pub.size() != 87 || pub[43] != '.') return false;
    Bytes bx, by;
    if (!util::fromBase64Url(std::string_view(pub).substr(0, 43), bx) ||
        !util::fromBase64Url(std::string_view(pub).substr(44), by))
        return false;
    if (bx.size() != 32 || by.size() != 32) return false;
    if (!crypto::p256ValidatePublic(bx, by)) return false;
    x = std::move(bx);
    y = std::move(by);
    return true;
}

std::string peerIdFromPub(const std::string& compact) {
    return encodeBase62(crypto::sha256("trystero:pid:v1:" + compact), 20);
}

std::string userIdFromPub(const std::string& compact) {
    return encodeBase62(crypto::sha256("trystero:uid:v1:" + compact), 22);
}

bool isValidPeerId(const std::string& id) {
    if (id.size() != 20) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
}

bool isValidUserId(const std::string& id) {
    if (id.size() != 22) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
}

std::vector<std::string> extractDtlsFingerprints(const std::string& sdp) {
    std::set<std::string> found;
    size_t pos = 0;
    const std::string key = "a=fingerprint:";
    while (pos < sdp.size()) {
        size_t eol = sdp.find_first_of("\r\n", pos);
        if (eol == std::string::npos) eol = sdp.size();
        if (sdp.compare(pos, key.size(), key) == 0) {
            std::string val = sdp.substr(pos + key.size(), eol - pos - key.size());
            size_t a = val.find_first_not_of(" \t");
            size_t b = val.find_last_not_of(" \t");
            if (a != std::string::npos) {
                val = val.substr(a, b - a + 1);
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                found.insert(val);
            }
        }
        pos = eol + 1;
    }
    return std::vector<std::string>(found.begin(), found.end());
}

} // namespace protocol
} // namespace wiistero
