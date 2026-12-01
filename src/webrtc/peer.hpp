#pragma once

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/executor.hpp"
#include "webrtc/webrtc_backend.hpp"

namespace wiistero {
namespace webrtc {

struct Signal {
    std::string type; ///< "offer", "answer" or "candidate"
    std::string sdp;  ///< SDP, or the JSON-encoded RTCIceCandidateInit for "candidate"
};

struct PeerOptions {
    RtcSettings rtc;
    RtcFactory factory;
    bool trickleIce = true;
    uint32_t iceTimeoutMs = 15000;
    bool expectsTurn = false;
    bool expectsStun = false;
};

/// Port of Trystero's peer.ts: one RTCPeerConnection + the in-band "data" channel, with the same
/// signaling, ICE-wait and disconnect semantics. Networking-thread only.
class Peer : public std::enable_shared_from_this<Peer> {
public:
    static std::shared_ptr<Peer> create(bool initiator, PeerOptions options, core::Executor& exec);
    ~Peer();

    bool isDead() const { return closed_; }
    bool initiator() const { return initiator_; }

    void onConnect(std::function<void()> fn) { connectHandler_ = std::move(fn); }
    void onClose(std::function<void()> fn) { closeHandler_ = std::move(fn); }
    void onError(std::function<void(const std::string&)> fn) { errorHandler_ = std::move(fn); }
    /// Binds the frame handler; frames received earlier are replayed in order.
    void onData(std::function<void(const Bytes&)> fn);
    /// Reports connection-state changes (deduplicated).
    void onConnectionState(std::function<void(PcState)> fn) { stateHandler_ = std::move(fn); }
    /// Appends a signal handler; queued signals are flushed to the first handler.
    void addSignalHandler(std::function<void(const Signal&)> fn);

    /// Offerer: resolves with the initial offer (nullopt if the peer died first).
    void getOffer(std::function<void(std::optional<Signal>)> cb);
    /// Applies a remote offer/answer/candidate.
    void signal(const Signal& s);

    bool sendData(const Bytes& frame);
    void destroy();

    bool channelOpen() const;
    size_t bufferedAmount() const;
    size_t maxMessageSize() const;
    std::string localSdp() const;
    std::string remoteSdp() const;
    PcState state() const;
    PcState iceState() const;

    enum class Health { Live, Transient, Stale };
    /// Trystero's getConnectedPeerHealth().
    Health health() const;
    Peer(bool initiator, PeerOptions options, core::Executor& exec);
    void init();
    void bindBackend();
    void onLocalDescription(const std::string& type, const std::string& sdp);
    void onLocalCandidate(const std::string& candidate, const std::string& mid);
    void onGathering(GatheringState s);
    void onPcState();
    void onChannelOpen();
    void onChannelClosed();
    void onMessage(Bytes&& data);
    void finishGathering();
    void emitSignal(const Signal& s);
    void settleInitialOffer(const std::optional<Signal>& s);
    void emitClose();
    void flushRemoteCandidates();
    bool candidateApplicable(const std::string& ufrag) const;
    void failData();
    void cancelTimer(uint64_t& id);
    std::string remoteUfrag() const;
    std::string localUfrag() const;

    bool initiator_;
    PeerOptions opt_;
    core::Executor& exec_;
    std::unique_ptr<RtcConnection> conn_;
    bool closed_ = false;

    std::function<void()> connectHandler_;
    std::function<void()> closeHandler_;
    std::function<void(const std::string&)> errorHandler_;
    std::function<void(const Bytes&)> dataHandler_;
    std::vector<std::function<void(const Signal&)>> signalHandlers_;
    std::deque<Signal> pendingSignals_;

    // data buffering before a handler is bound
    std::deque<Bytes> pendingData_;
    uint64_t pendingDataTimer_ = 0;

    // offer handling
    bool initialOfferPending_ = true;
    std::optional<Signal> settledOffer_;
    std::vector<std::function<void(std::optional<Signal>)>> offerWaiters_;

    // ICE gathering (non-trickle)
    bool gatherPending_ = false;
    std::string gatherType_;
    uint64_t gatherTimeoutTimer_ = 0;
    uint64_t gatherSettleTimer_ = 0;

    // remote candidates
    struct RemoteCandidate {
        std::string candidate, mid, ufrag;
    };
    std::deque<RemoteCandidate> pendingRemote_;
    bool hasRemoteDescription_ = false;
    bool hasLocalDescription_ = false;

    // disconnect grace
    uint64_t graceTimer_ = 0;
    bool channelOpenSeen_ = false;
    std::function<void(PcState)> stateHandler_;
    PcState lastReportedState_ = PcState::Closed;
    bool reportedAny_ = false;
};

} // namespace webrtc
} // namespace wiistero
