#include "wiistero/identity.hpp"

#include "crypto/crypto.hpp"
#include "protocol/handshake.hpp"
#include "protocol/trystero.hpp"
#include "utils/util.hpp"

namespace wiistero {

namespace {
const char* kUserKeyPrefix = "trystero_uk_";
} // namespace

struct IdentityAccess {
    static std::shared_ptr<UserIdentity> make(const crypto::P256Key& key) {
        std::shared_ptr<UserIdentity> id(new UserIdentity);
        id->d_ = util::toBase64Url(key.d);
        id->x_ = util::toBase64Url(key.x);
        id->y_ = util::toBase64Url(key.y);
        id->compactPub_ = id->x_ + "." + id->y_;
        id->userId_ = protocol::userIdFromPub(id->compactPub_);
        return id;
    }
};

std::shared_ptr<UserIdentity> UserIdentity::generate() {
    crypto::P256Key key;
    if (!crypto::p256Generate(key)) return nullptr;
    return IdentityAccess::make(key);
}

std::shared_ptr<UserIdentity> UserIdentity::import(const std::string& keyOrJwk) {
    std::string s = keyOrJwk;
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t b = s.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) return nullptr;
    s = s.substr(a, b - a + 1);
    std::string jsonText;
    std::string prefix = kUserKeyPrefix;
    if (s.compare(0, prefix.size(), prefix) == 0) {
        Bytes raw;
        if (!util::fromBase64Url(std::string_view(s).substr(prefix.size()), raw)) return nullptr;
        jsonText.assign(raw.begin(), raw.end());
    } else if (s[0] == '{') {
        jsonText = s;
    } else {
        return nullptr;
    }
    Json j;
    if (!Json::parse(jsonText, j) || !j.isObject()) return nullptr;
    const Json& d = j.get("d");
    const Json& x = j.get("x");
    const Json& y = j.get("y");
    if (!d.isString() || !x.isString() || !y.isString()) return nullptr;
    if (j.has("kty") && j.get("kty").asString() != "EC") return nullptr;
    if (j.has("crv") && j.get("crv").asString() != "P-256") return nullptr;
    Bytes db, xb, yb;
    if (!util::fromBase64Url(d.asString(), db) || db.size() != 32) return nullptr;
    if (!util::fromBase64Url(x.asString(), xb) || !util::fromBase64Url(y.asString(), yb)) return nullptr;
    crypto::P256Key key;
    if (!crypto::p256FromPrivate(db, key)) return nullptr;
    if (key.x != xb || key.y != yb) return nullptr; // public part must match the scalar
    return IdentityAccess::make(key);
}

std::string UserIdentity::exportKey() const {
    Json j = Json::object();
    j.set("d", d_);
    j.set("x", x_);
    j.set("y", y_);
    std::string text = j.dump();
    return std::string(kUserKeyPrefix) + util::toBase64Url(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

Bytes UserIdentity::sign(const Bytes& payload) const {
    Bytes d;
    if (!util::fromBase64Url(d_, d)) return {};
    return crypto::p256Sign(d, payload.data(), payload.size());
}

} // namespace wiistero
