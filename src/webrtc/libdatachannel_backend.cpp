#include "webrtc/webrtc_backend.hpp"

#include <cstring>
#include <mutex>

#include "wiistero/log.hpp"

#if defined(WIISTERO_HAVE_LIBDATACHANNEL)
#include <rtc/rtc.hpp>
#endif

namespace wiistero {
namespace webrtc {

std::vector<IceServer> resolveIceServers(const IceConfig& config) {
    std::vector<IceServer> servers;
    if (config.useDefaultServers) servers = defaultIceServers();
    for (const auto& s : config.additionalServers) servers.push_back(s);
    return servers;
}

std::string applyDtlsRole(const std::string& sdp, bool isOffer, DtlsRole role) {
    if (!isOffer || role != DtlsRole::Client) return sdp;
    static const std::string from = "a=setup:actpass";
    std::string out = sdp;
    for (size_t pos = out.find(from); pos != std::string::npos; pos = out.find(from, pos)) {
        out.replace(pos, from.size(), "a=setup:active");
    }
    return out;
}

#if defined(WIISTERO_HAVE_LIBDATACHANNEL)

namespace {

struct ParsedIce {
    std::string scheme, host;
    uint16_t port = 0;
    std::string transport;
};

bool parseIceUrl(const std::string& url, ParsedIce& out) {
    size_t colon = url.find(':');
    if (colon == std::string::npos) return false;
    ParsedIce p;
    p.scheme = url.substr(0, colon);
    for (auto& c : p.scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (p.scheme != "stun" && p.scheme != "stuns" && p.scheme != "turn" && p.scheme != "turns") return false;
    std::string rest = url.substr(colon + 1);
    size_t q = rest.find('?');
    if (q != std::string::npos) {
        std::string query = rest.substr(q + 1);
        rest = rest.substr(0, q);
        size_t t = query.find("transport=");
        if (t != std::string::npos) p.transport = query.substr(t + 10);
    }
    p.port = (p.scheme == "stuns" || p.scheme == "turns") ? 5349 : 3478;
    if (!rest.empty() && rest[0] == '[') {
        size_t end = rest.find(']');
        if (end == std::string::npos) return false;
        p.host = rest.substr(1, end - 1);
        if (end + 1 < rest.size() && rest[end + 1] == ':') p.port = static_cast<uint16_t>(std::atoi(rest.c_str() + end + 2));
    } else {
        size_t pc = rest.rfind(':');
        if (pc != std::string::npos) {
            p.host = rest.substr(0, pc);
            p.port = static_cast<uint16_t>(std::atoi(rest.c_str() + pc + 1));
        } else {
            p.host = rest;
        }
    }
    if (p.host.empty()) return false;
    out = p;
    return true;
}

PcState mapState(rtc::PeerConnection::State s) {
    switch (s) {
    case rtc::PeerConnection::State::New: return PcState::New;
    case rtc::PeerConnection::State::Connecting: return PcState::Connecting;
    case rtc::PeerConnection::State::Connected: return PcState::Connected;
    case rtc::PeerConnection::State::Disconnected: return PcState::Disconnected;
    case rtc::PeerConnection::State::Failed: return PcState::Failed;
    case rtc::PeerConnection::State::Closed: return PcState::Closed;
    }
    return PcState::New;
}

PcState mapIceState(rtc::PeerConnection::IceState s) {
    switch (s) {
    case rtc::PeerConnection::IceState::New: return PcState::New;
    case rtc::PeerConnection::IceState::Checking: return PcState::Connecting;
    case rtc::PeerConnection::IceState::Connected:
    case rtc::PeerConnection::IceState::Completed: return PcState::Connected;
    case rtc::PeerConnection::IceState::Disconnected: return PcState::Disconnected;
    case rtc::PeerConnection::IceState::Failed: return PcState::Failed;
    case rtc::PeerConnection::IceState::Closed: return PcState::Closed;
    }
    return PcState::New;
}

class DataChannelConnection : public RtcConnection {
public:
    explicit DataChannelConnection(const RtcSettings& settings) : dtlsRole_(settings.dtlsRole) {
        // Route libdatachannel/libjuice diagnostics (ICE gathering, DTLS, SCTP) into Wiistero's logger. libdatachannel only
        // formats messages Wiistero would deliver: at Debug it formats several lines per packet, which slow CPUs feel.
        const rtc::LogLevel rtcLevel = settings.verboseLogging                 ? rtc::LogLevel::Verbose
                                       : detail::logs(LogLevel::Debug) ? rtc::LogLevel::Debug
                                       : detail::logs(LogLevel::Info)  ? rtc::LogLevel::Info
                                                                       : rtc::LogLevel::Warning;
        rtc::InitLogger(rtcLevel, [](rtc::LogLevel level, std::string message) {
            switch (level) {
            case rtc::LogLevel::Fatal:
            case rtc::LogLevel::Error: WLOG_ERROR("[rtc] %s", message.c_str()); break;
            case rtc::LogLevel::Warning: WLOG_WARN("[rtc] %s", message.c_str()); break;
            case rtc::LogLevel::Info: WLOG_INFO("[rtc] %s", message.c_str()); break;
            default: WLOG_DEBUG("[rtc] %s", message.c_str()); break;
            }
        });
        static std::once_flag sctpOnce;
        std::call_once(sctpOnce, [] {
            // Constrained platforms shrink libdatachannel's footprint at build time:
            // -DWIISTERO_RTC_SCTP_BUFFER_BYTES=<bytes> sets the SCTP send and receive buffers (default: libdatachannel's own).
#ifdef WIISTERO_RTC_SCTP_BUFFER_BYTES
            rtc::SctpSettings sctp;
            sctp.recvBufferSize = WIISTERO_RTC_SCTP_BUFFER_BYTES;
            sctp.sendBufferSize = WIISTERO_RTC_SCTP_BUFFER_BYTES;
            rtc::SetSctpSettings(sctp);
#endif
        });
        rtc::Configuration cfg;
        for (const auto& s : settings.iceServers) {
            for (const auto& url : s.urls) {
                ParsedIce p;
                if (!parseIceUrl(url, p)) {
                    WLOG_WARN("ignoring unsupported ICE server URL: %s", url.c_str());
                    continue;
                }
                try {
                    if (p.scheme == "stun" || p.scheme == "stuns") {
                        cfg.iceServers.emplace_back(rtc::IceServer(p.host, p.port));
                    } else {
                        rtc::IceServer::RelayType rt = rtc::IceServer::RelayType::TurnUdp;
                        if (p.scheme == "turns") rt = rtc::IceServer::RelayType::TurnTls;
                        else if (p.transport == "tcp") rt = rtc::IceServer::RelayType::TurnTcp;
                        cfg.iceServers.emplace_back(rtc::IceServer(p.host, p.port, s.username, s.credential, rt));
                    }
                } catch (const std::exception& e) {
                    WLOG_WARN("bad ICE server %s: %s", url.c_str(), e.what());
                }
            }
        }
        if (settings.relayOnly) cfg.iceTransportPolicy = rtc::TransportPolicy::Relay;
        cfg.disableAutoNegotiation = true;
        if (settings.portRangeBegin) {
            cfg.portRangeBegin = settings.portRangeBegin;
            cfg.portRangeEnd = settings.portRangeEnd ? settings.portRangeEnd : settings.portRangeBegin;
        }
        pc_ = std::make_shared<rtc::PeerConnection>(cfg);
    }

    ~DataChannelConnection() override { close(); }

    void setCallbacks(Callbacks cb) override {
        cb_ = std::make_shared<Callbacks>(std::move(cb));
        auto cbs = cb_;
        pc_->onLocalDescription([cbs, role = dtlsRole_](rtc::Description d) {
            if (cbs->onLocalDescription)
                cbs->onLocalDescription(d.typeString(),
                                        applyDtlsRole(std::string(d), d.type() == rtc::Description::Type::Offer, role));
        });
        pc_->onLocalCandidate([cbs](rtc::Candidate c) {
            if (cbs->onLocalCandidate) cbs->onLocalCandidate(c.candidate(), c.mid());
        });
        pc_->onGatheringStateChange([cbs](rtc::PeerConnection::GatheringState s) {
            if (!cbs->onGatheringState) return;
            cbs->onGatheringState(s == rtc::PeerConnection::GatheringState::Complete
                                      ? GatheringState::Complete
                                      : s == rtc::PeerConnection::GatheringState::InProgress ? GatheringState::InProgress
                                                                                             : GatheringState::New);
        });
        pc_->onStateChange([cbs](rtc::PeerConnection::State s) {
            if (cbs->onState) cbs->onState(mapState(s));
        });
        pc_->onIceStateChange([cbs](rtc::PeerConnection::IceState s) {
            if (cbs->onIceState) cbs->onIceState(mapIceState(s));
        });
        pc_->onDataChannel([this, cbs](std::shared_ptr<rtc::DataChannel> dc) { attachChannel(dc, cbs); });
    }

    void createDataChannel(const std::string& label) override {
        auto dc = pc_->createDataChannel(label);
        attachChannel(dc, cb_);
    }

    bool setLocalDescription(const std::string& type) override {
        try {
            if (type == "offer") pc_->setLocalDescription(rtc::Description::Type::Offer);
            else if (type == "answer") pc_->setLocalDescription(rtc::Description::Type::Answer);
            else pc_->setLocalDescription();
            return true;
        } catch (const std::exception& e) {
            WLOG_WARN("setLocalDescription failed: %s", e.what());
            return false;
        }
    }

    bool setRemoteDescription(const std::string& type, const std::string& sdp, std::string& error) override {
        try {
            pc_->setRemoteDescription(rtc::Description(sdp, type));
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }

    bool addRemoteCandidate(const std::string& candidate, const std::string& mid, std::string& error) override {
        try {
            pc_->addRemoteCandidate(rtc::Candidate(candidate, mid));
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }

    std::string localSdp() override {
        auto pc = pcPtr();
        if (!pc) return {};
        auto d = pc->localDescription();
        return d ? applyDtlsRole(std::string(*d), d->type() == rtc::Description::Type::Offer, dtlsRole_) : std::string();
    }
    std::string remoteSdp() override {
        auto pc = pcPtr();
        if (!pc) return {};
        auto d = pc->remoteDescription();
        return d ? std::string(*d) : std::string();
    }
    GatheringState gatheringState() override {
        auto pc = pcPtr();
        if (!pc) return GatheringState::Complete;
        auto s = pc->gatheringState();
        return s == rtc::PeerConnection::GatheringState::Complete
                   ? GatheringState::Complete
                   : s == rtc::PeerConnection::GatheringState::InProgress ? GatheringState::InProgress : GatheringState::New;
    }
    PcState state() override {
        auto pc = pcPtr();
        return pc ? mapState(pc->state()) : PcState::Closed;
    }
    PcState iceState() override {
        auto pc = pcPtr();
        return pc ? mapIceState(pc->iceState()) : PcState::Closed;
    }

    bool channelOpen() override {
        auto dc = channel();
        return dc && dc->isOpen();
    }

    bool sendMessage(const Bytes& data) override {
        auto dc = channel();
        if (!dc) return false;
        try {
            return dc->send(reinterpret_cast<const std::byte*>(data.data()), data.size());
        } catch (const std::exception&) {
            return false;
        }
    }

    size_t bufferedAmount() override {
        auto dc = channel();
        try {
            return dc ? dc->bufferedAmount() : 0;
        } catch (const std::exception&) {
            return 0;
        }
    }

    size_t maxMessageSize() override {
        try {
            auto dc = channel();
            return dc ? dc->maxMessageSize() : 0;
        } catch (const std::exception&) {
            return 0;
        }
    }

    void close() override {
        std::shared_ptr<rtc::PeerConnection> pc;
        std::shared_ptr<rtc::DataChannel> dc;
        {
            std::lock_guard<std::mutex> lock(m_);
            pc = std::move(pc_);
            dc = std::move(dc_);
        }
        if (!pc) return;
        try {
            if (dc) {
                dc->resetCallbacks();
                dc->close();
            }
            pc->resetCallbacks();
            pc->close();
        } catch (const std::exception&) {
        }
    }

private:
    std::shared_ptr<rtc::PeerConnection> pcPtr() {
        std::lock_guard<std::mutex> lock(m_);
        return pc_;
    }

    std::shared_ptr<rtc::DataChannel> channel() {
        std::lock_guard<std::mutex> lock(m_);
        return dc_;
    }

    void attachChannel(std::shared_ptr<rtc::DataChannel> dc, std::shared_ptr<Callbacks> cbs) {
        {
            std::lock_guard<std::mutex> lock(m_);
            if (dc_ && dc_ != dc) {
                dc_->resetCallbacks();
                dc_->close();
            }
            dc_ = dc;
        }
        dc->setBufferedAmountLowThreshold(65535);
        dc->onOpen([cbs] {
            if (cbs->onChannelOpen) cbs->onChannelOpen();
        });
        dc->onClosed([cbs] {
            if (cbs->onChannelClosed) cbs->onChannelClosed();
        });
        dc->onError([cbs](std::string e) {
            if (cbs->onChannelError) cbs->onChannelError(e);
        });
        dc->onMessage(
            [cbs](rtc::binary b) {
                if (cbs->onMessage) {
                    Bytes out(b.size());
                    if (!b.empty()) std::memcpy(out.data(), b.data(), b.size());
                    cbs->onMessage(std::move(out));
                }
            },
            [](std::string) { /* Trystero only uses binary frames */ });
        if (dc->isOpen() && cbs->onChannelOpen) cbs->onChannelOpen();
    }

    std::mutex m_;
    std::shared_ptr<rtc::PeerConnection> pc_;
    DtlsRole dtlsRole_ = DtlsRole::Client;
    std::shared_ptr<rtc::DataChannel> dc_;
    std::shared_ptr<Callbacks> cb_;
};

} // namespace

std::unique_ptr<RtcConnection> makeDefaultConnection(const RtcSettings& settings) {
    try {
        return std::make_unique<DataChannelConnection>(settings);
    } catch (const std::exception& e) {
        WLOG_ERROR("failed to create peer connection: %s", e.what());
        return nullptr;
    }
}

#else

std::unique_ptr<RtcConnection> makeDefaultConnection(const RtcSettings&) { return nullptr; }

#endif

} // namespace webrtc
} // namespace wiistero
