#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "wiistero/config.hpp"
#include "wiistero/types.hpp"

namespace wiistero {
namespace webrtc {

struct RtcSettings {
    std::vector<IceServer> iceServers;
    bool relayOnly = false;
    DtlsRole dtlsRole = DtlsRole::Client;
    bool verboseLogging = false;
    uint16_t portRangeBegin = 0;
    uint16_t portRangeEnd = 0;
};

enum class PcState { New, Connecting, Connected, Disconnected, Failed, Closed };
enum class GatheringState { New, InProgress, Complete };

/// Minimal WebRTC peer-connection surface Wiistero needs (one in-band data channel, label "data").
/// All callbacks may be invoked from arbitrary backend threads; consumers must re-post to their own
/// thread. Implementations must tolerate close() being called from any thread.
class RtcConnection {
public:
    struct Callbacks {
        std::function<void(const std::string& type, const std::string& sdp)> onLocalDescription;
        std::function<void(const std::string& candidate, const std::string& mid)> onLocalCandidate;
        std::function<void(GatheringState)> onGatheringState;
        std::function<void(PcState)> onState;
        std::function<void(PcState)> onIceState;
        std::function<void()> onChannelOpen;
        std::function<void()> onChannelClosed;
        std::function<void(const std::string&)> onChannelError;
        std::function<void(Bytes&&)> onMessage;
    };

    virtual ~RtcConnection() = default;
    virtual void setCallbacks(Callbacks callbacks) = 0;
    /// Offerer: creates the (non-negotiated) "data" channel.
    virtual void createDataChannel(const std::string& label) = 0;
    /// type: "offer", "answer" (answerer, after a remote offer) or "" (let the backend choose).
    virtual bool setLocalDescription(const std::string& type) = 0;
    virtual bool setRemoteDescription(const std::string& type, const std::string& sdp, std::string& error) = 0;
    virtual bool addRemoteCandidate(const std::string& candidate, const std::string& mid, std::string& error) = 0;
    /// Current local SDP including candidates gathered so far (empty if none).
    virtual std::string localSdp() = 0;
    virtual std::string remoteSdp() = 0;
    virtual GatheringState gatheringState() = 0;
    virtual PcState state() = 0;
    virtual PcState iceState() = 0;
    virtual bool channelOpen() = 0;
    virtual bool sendMessage(const Bytes& data) = 0;
    virtual size_t bufferedAmount() = 0;
    /// Largest message the SCTP association accepts (0 if unknown).
    virtual size_t maxMessageSize() = 0;
    virtual void close() = 0;
};

using RtcFactory = std::function<std::unique_ptr<RtcConnection>(const RtcSettings&)>;

/// Default backend (libdatachannel). Returns nullptr if Wiistero was built without WebRTC.
std::unique_ptr<RtcConnection> makeDefaultConnection(const RtcSettings& settings);

/// Applies `role` to a local description before it is signaled: with DtlsRole::Client an offer's
/// `a=setup:actpass` becomes `a=setup:active`. Answers and DtlsRole::Standard are returned unchanged.
std::string applyDtlsRole(const std::string& sdp, bool isOffer, DtlsRole role);

/// Flattens IceConfig into the server list Trystero would use (defaults first, then additional servers).
std::vector<IceServer> resolveIceServers(const IceConfig& config);

} // namespace webrtc
} // namespace wiistero
