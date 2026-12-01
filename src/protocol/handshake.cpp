#include "protocol/handshake.hpp"

#include "crypto/crypto.hpp"
#include "protocol/trystero.hpp"
#include "utils/util.hpp"

namespace wiistero {
namespace protocol {

namespace {
const char* kStepKey = "__trystero_id";
const char* kDomain = "trystero:id-hs:v2";

Json stringArray(const std::vector<std::string>& v) {
    Json a = Json::array();
    for (const auto& s : v) a.push(Json(s));
    return a;
}

std::string join(const std::vector<std::string>& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) out += ",";
        out += v[i];
    }
    return out;
}
} // namespace

std::shared_ptr<EndpointIdentity> EndpointIdentity::generate() {
    crypto::P256Key key;
    if (!crypto::p256Generate(key)) return nullptr;
    auto id = std::make_shared<EndpointIdentity>();
    id->d = key.d;
    id->x = key.x;
    id->y = key.y;
    id->compact = compactPub(key.x, key.y);
    id->peerId = peerIdFromPub(id->compact);
    return id;
}

Bytes EndpointIdentity::sign(const Bytes& payload) const { return crypto::p256Sign(d, payload.data(), payload.size()); }

IdentityHandshake::IdentityHandshake(Params params, SendFn send) : p_(std::move(params)), send_(std::move(send)) {}

IdentityHandshake::State IdentityHandshake::fail(const std::string& message) {
    state_ = State::Failed;
    error_ = message;
    return state_;
}

Json IdentityHandshake::claimsMessage(int step, const std::string& nonce) const {
    Json m = Json::object();
    m.set(kStepKey, step);
    m.set("n", nonce);
    m.set("dtls", stringArray(p_.localDtls));
    m.set("uid", p_.user->userId());
    m.set("pk", p_.endpoint->compact);
    m.set("uk", p_.user->publicKey());
    return m;
}

Bytes IdentityHandshake::encodeTranscript(const std::string& initPeerId, const std::string& respPeerId,
                                          const std::string& initNonce, const std::string& respNonce,
                                          const std::vector<std::string>& initDtls,
                                          const std::vector<std::string>& respDtls, const std::string& initUid,
                                          const std::string& respUid) const {
    Json t = Json::array();
    t.push(Json(kDomain));
    t.push(Json(p_.appId));
    t.push(Json(p_.roomId));
    t.push(Json(initPeerId));
    t.push(Json(respPeerId));
    t.push(Json(initNonce));
    t.push(Json(respNonce));
    t.push(stringArray(initDtls));
    t.push(stringArray(respDtls));
    t.push(Json(initUid));
    t.push(Json(respUid));
    return util::toBytes(t.dump());
}

bool IdentityHandshake::verifyClaims(const Json& msg, int step, Claims& c) {
    if (!msg.isObject()) return false;
    const Json& st = msg.get(kStepKey);
    if (!st.isNumber() || st.asInt() != step) return false;
    const Json& n = msg.get("n");
    const Json& dtls = msg.get("dtls");
    const Json& uid = msg.get("uid");
    const Json& pk = msg.get("pk");
    const Json& uk = msg.get("uk");
    if (!n.isString() || n.asString().size() < 16 || !dtls.isArray() || !uid.isString() || uid.asString().empty() ||
        !pk.isString() || !uk.isString())
        return false;
    if (step == 2 && (!msg.get("ps").isString() || !msg.get("us").isString())) return false;
    c.nonce = n.asString();
    c.uid = uid.asString();
    c.pk = pk.asString();
    c.uk = uk.asString();
    if (step == 2) {
        c.ps = msg.get("ps").asString();
        c.us = msg.get("us").asString();
    }
    for (const auto& d : dtls.items())
        if (d.isString()) c.dtls.push_back(d.asString());
    if ((!p_.remoteDtls.empty() && join(p_.remoteDtls) != join(c.dtls)) || (!p_.localDtls.empty() && c.dtls.empty())) {
        error_ = "DTLS fingerprint mismatch";
        return false;
    }
    if (!parseCompactPub(c.pk, c.pkX, c.pkY) || !parseCompactPub(c.uk, c.ukX, c.ukY)) return false;
    if (peerIdFromPub(c.pk) != p_.remotePeerId) return false;
    if (!isValidUserId(c.uid) || userIdFromPub(c.uk) != c.uid) return false;
    return true;
}

bool IdentityHandshake::verifyDual(const Bytes& transcript, const std::string& ps, const std::string& us,
                                   const Claims& c) {
    Bytes psig, usig;
    if (!util::fromBase64Url(ps, psig) || !util::fromBase64Url(us, usig)) return false;
    return crypto::p256Verify(c.pkX, c.pkY, psig, transcript.data(), transcript.size()) &&
           crypto::p256Verify(c.ukX, c.ukY, usig, transcript.data(), transcript.size());
}

void IdentityHandshake::start() {
    if (!p_.initiator || step_ != 0) return;
    initNonce_ = util::randomUuid();
    step_ = 1;
    send_(claimsMessage(1, initNonce_));
}

IdentityHandshake::State IdentityHandshake::onMessage(const Json& msg) {
    if (state_ != State::Pending) return state_;
    const std::string failMsg = "peer identity verification failed";
    if (p_.initiator) {
        if (step_ != 1) return fail(failMsg);
        Claims c;
        if (!verifyClaims(msg, 2, c)) return fail(error_.empty() ? failMsg : error_);
        const auto& respDtls = p_.remoteDtls.empty() ? c.dtls : p_.remoteDtls;
        Bytes transcript = encodeTranscript(p_.endpoint->peerId, p_.remotePeerId, initNonce_, c.nonce, p_.localDtls,
                                            respDtls, p_.user->userId(), c.uid);
        if (!verifyDual(transcript, c.ps, c.us, c)) return fail(failMsg);
        verified_ = {c.uid, c.pk, c.uk};
        Json m3 = Json::object();
        m3.set(kStepKey, 3);
        m3.set("ps", util::toBase64Url(p_.endpoint->sign(transcript)));
        m3.set("us", util::toBase64Url(p_.user->sign(transcript)));
        bool allowed = !onVerified || onVerified(verified_);
        send_(m3);
        if (!allowed) return fail("peer banned");
        state_ = State::Done;
        return state_;
    }
    // responder
    if (step_ == 0) {
        Claims c;
        if (!verifyClaims(msg, 1, c)) return fail(error_.empty() ? failMsg : error_);
        respNonce_ = util::randomUuid();
        const auto& initDtls = p_.remoteDtls.empty() ? c.dtls : p_.remoteDtls;
        transcript_ = encodeTranscript(p_.remotePeerId, p_.endpoint->peerId, c.nonce, respNonce_, initDtls, p_.localDtls,
                                       c.uid, p_.user->userId());
        remote_ = c;
        Json m2 = claimsMessage(2, respNonce_);
        m2.set("ps", util::toBase64Url(p_.endpoint->sign(transcript_)));
        m2.set("us", util::toBase64Url(p_.user->sign(transcript_)));
        step_ = 2;
        send_(m2);
        return state_;
    }
    if (step_ == 2) {
        if (!msg.isObject() || !msg.get(kStepKey).isNumber() || msg.get(kStepKey).asInt() != 3 ||
            !msg.get("ps").isString() || !msg.get("us").isString())
            return fail(failMsg);
        if (!verifyDual(transcript_, msg.get("ps").asString(), msg.get("us").asString(), remote_)) return fail(failMsg);
        verified_ = {remote_.uid, remote_.pk, remote_.uk};
        if (onVerified && !onVerified(verified_)) return fail("peer banned");
        state_ = State::Done;
        return state_;
    }
    return fail(failMsg);
}

} // namespace protocol
} // namespace wiistero
