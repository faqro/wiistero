#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "wiistero/identity.hpp"
#include "wiistero/json.hpp"
#include "wiistero/types.hpp"

namespace wiistero {
namespace protocol {

/// Ephemeral per-process signing key; its hash is the 20-character peerId.
struct EndpointIdentity {
    Bytes d;
    Bytes x;
    Bytes y;
    std::string compact;
    std::string peerId;

    static std::shared_ptr<EndpointIdentity> generate();
    Bytes sign(const Bytes& payload) const;
};

struct VerifiedIdentity {
    std::string userId;
    std::string peerPub;
    std::string userPub;
};

/// Trystero 0.27 DTLS-bound dual-signature handshake (core/dist/handshake.mjs, "id-hs" v2).
/// Messages travel as JSON over the "@_hsdata" internal action.
class IdentityHandshake {
public:
    struct Params {
        std::string appId;
        std::string roomId; ///< resolved room ID
        std::string remotePeerId;
        std::shared_ptr<EndpointIdentity> endpoint;
        std::shared_ptr<UserIdentity> user;
        std::vector<std::string> localDtls;
        std::vector<std::string> remoteDtls;
        bool initiator = false;
    };
    enum class State { Pending, Done, Failed };

    using SendFn = std::function<void(const Json&)>;
    IdentityHandshake(Params params, SendFn send);

    /// Initiator: sends step 1. Responder: no-op.
    void start();
    /// Feeds a received handshake message.
    State onMessage(const Json& message);

    State state() const { return state_; }
    const std::string& error() const { return error_; }
    const VerifiedIdentity& verified() const { return verified_; }
    /// Fired once the remote identity is verified, before the final step is sent.
    std::function<bool(const VerifiedIdentity&)> onVerified;

private:
    struct Claims {
        std::string nonce, uid, pk, uk, ps, us;
        std::vector<std::string> dtls;
        Bytes pkX, pkY, ukX, ukY;
    };
    bool verifyClaims(const Json& msg, int step, Claims& out);
    bool verifyDual(const Bytes& transcript, const std::string& ps, const std::string& us, const Claims& c);
    Bytes encodeTranscript(const std::string& initPeerId, const std::string& respPeerId, const std::string& initNonce,
                           const std::string& respNonce, const std::vector<std::string>& initDtls,
                           const std::vector<std::string>& respDtls, const std::string& initUid,
                           const std::string& respUid) const;
    Json claimsMessage(int step, const std::string& nonce) const;
    State fail(const std::string& message);

    Params p_;
    SendFn send_;
    State state_ = State::Pending;
    std::string error_;
    VerifiedIdentity verified_;
    int step_ = 0; // initiator: 1 sent; responder: 0 waiting for step1, 2 sent
    std::string initNonce_, respNonce_;
    Bytes transcript_;
    Claims remote_;
};

} // namespace protocol
} // namespace wiistero
