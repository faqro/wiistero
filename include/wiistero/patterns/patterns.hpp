#pragma once

// Application-level patterns built on top of Wiistero rooms. They mirror the patterns Glimmerdeep
// implements on top of Trystero (mesh-with-relay fallback, heartbeat/stale detection, deterministic
// host migration, signaling-backend failover). The cores are pure logic with injected I/O so they can
// be unit tested; thin adapters bind them to a Room.

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "wiistero/client.hpp"
#include "wiistero/room.hpp"

namespace wiistero {
namespace patterns {

// ===================================================================== host election

/// Deterministic host election: the earliest-joined peer wins; ties (or unknown order) fall back to
/// the lexicographically lowest peer ID. Every peer computes the same answer from the same join order,
/// but join order differs per observer, so the lowest-ID rule is the cross-peer-stable fallback.
class HostElection {
public:
    enum class Rule { EarliestJoined, LowestPeerId };

    explicit HostElection(std::string selfId, Rule rule = Rule::LowestPeerId)
        : selfId_(std::move(selfId)), rule_(rule) {
        order_.push_back(selfId_);
    }

    void peerJoined(const std::string& id) {
        if (std::find(order_.begin(), order_.end(), id) == order_.end()) order_.push_back(id);
        update();
    }
    void peerLeft(const std::string& id) {
        order_.erase(std::remove(order_.begin(), order_.end(), id), order_.end());
        update();
    }

    const std::string& host() const { return host_; }
    bool isHost() const { return host_ == selfId_; }
    std::function<void(const std::string& newHost)> onHostChanged;

    /// Pure helper: elect among `ids` (must include everyone, self included).
    static std::string elect(const std::vector<std::string>& ids, Rule rule = Rule::LowestPeerId) {
        if (ids.empty()) return {};
        if (rule == Rule::EarliestJoined) return ids.front();
        return *std::min_element(ids.begin(), ids.end());
    }

    /// Wires the election to a room's peer events (call once, before join traffic).
    void bind(Room& room) {
        for (auto& id : room.getPeers()) peerJoined(id);
        unsub_.push_back(room.onPeerJoin([this](const PeerEvent& e) { peerJoined(e.peerId); }));
        unsub_.push_back(room.onPeerLeave([this](const PeerEvent& e) { peerLeft(e.peerId); }));
    }
    void unbind() {
        for (auto& u : unsub_) u();
        unsub_.clear();
    }

private:
    void update() {
        std::string h = elect(order_, rule_);
        if (h != host_) {
            host_ = h;
            if (onHostChanged) onHostChanged(host_);
        }
    }
    std::string selfId_;
    Rule rule_;
    std::vector<std::string> order_;
    std::string host_;
    std::vector<Unsubscribe> unsub_;
};

// ===================================================================== heartbeat

struct HeartbeatOptions {
    uint32_t intervalMs = 3000;
    uint32_t pingTimeoutMs = 2500;
    uint32_t staleMs = 12000;
};

/// Polls peers with ping() every `intervalMs` (default 3000 ms, 2500 ms ping timeout) and reports peers
/// silent for more than `staleMs` (default 12000 ms). Any received traffic can be reported via touch().
class PeerHeartbeat {
public:
    using PingFn = std::function<void(const std::string& peerId, uint32_t timeoutMs,
                                      std::function<void(bool ok, uint32_t rttMs)> done)>;
    using NowFn = std::function<uint64_t()>;

    using Options = HeartbeatOptions;

PeerHeartbeat(PingFn ping, NowFn now, Options options = Options()) : ping_(std::move(ping)), now_(std::move(now)), opt_(options) {}

    void addPeer(const std::string& id) { lastSeen_[id] = now_(); }
    void removePeer(const std::string& id) {
        lastSeen_.erase(id);
        rtt_.erase(id);
    }
    void touch(const std::string& id) {
        auto it = lastSeen_.find(id);
        if (it != lastSeen_.end()) it->second = now_();
    }
    /// Last measured round-trip time, if any.
    std::optional<uint32_t> rtt(const std::string& id) const {
        auto it = rtt_.find(id);
        return it == rtt_.end() ? std::nullopt : std::optional<uint32_t>(it->second);
    }

    /// Call from the game loop.
    void update() {
        uint64_t now = now_();
        if (now - lastPoll_ >= opt_.intervalMs) {
            lastPoll_ = now;
            std::vector<std::string> ids;
            for (auto& kv : lastSeen_) ids.push_back(kv.first);
            for (auto& id : ids) {
                ping_(id, opt_.pingTimeoutMs, [this, id](bool ok, uint32_t ms) {
                    if (!ok) return;
                    rtt_[id] = ms;
                    touch(id);
                });
            }
        }
        std::vector<std::string> stale;
        for (auto& kv : lastSeen_)
            if (now > kv.second && now - kv.second > opt_.staleMs) stale.push_back(kv.first); // lastSeen may be newer than `now`
        for (auto& id : stale) {
            lastSeen_.erase(id);
            if (onStale) onStale(id);
        }
    }

    std::function<void(const std::string& peerId)> onStale;

    /// Binds to a room: tracks joins/leaves and pings with Room::ping.
    static std::unique_ptr<PeerHeartbeat> forRoom(Room& room, Options options = Options()) {
        Room* r = &room;
        auto hb = std::make_unique<PeerHeartbeat>(
            [r](const std::string& id, uint32_t timeout, std::function<void(bool, uint32_t)> done) {
                r->ping(id, [done](const Status& s, uint32_t ms) { done(s.ok, ms); }, timeout);
            },
            [] {
                using namespace std::chrono;
                return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
            },
            options);
        PeerHeartbeat* raw = hb.get();
        for (auto& id : room.getPeers()) raw->addPeer(id);
        hb->unsub_.push_back(room.onPeerJoin([raw](const PeerEvent& e) { raw->addPeer(e.peerId); }));
        hb->unsub_.push_back(room.onPeerLeave([raw](const PeerEvent& e) { raw->removePeer(e.peerId); }));
        return hb;
    }
    ~PeerHeartbeat() {
        for (auto& u : unsub_) u();
    }

private:
    PingFn ping_;
    NowFn now_;
    Options opt_;
    std::map<std::string, uint64_t> lastSeen_;
    std::map<std::string, uint32_t> rtt_;
    uint64_t lastPoll_ = 0;
    std::vector<Unsubscribe> unsub_;
};

// ===================================================================== relay fallback

/// Mesh-with-relay fallback: packets for a peer without a direct WebRTC connection are wrapped in an
/// envelope {id, ttl, from, to, type, data} and forwarded through directly connected peers (default
/// ttl 3, de-duplicated by envelope id). Use one shared Action (e.g. "relay") as the carrier.
class RelayFallback {
public:
    using SendFn = std::function<void(const std::string& directPeerId, const Json& envelope)>;
    using DeliverFn = std::function<void(const std::string& from, const std::string& type, const Json& data)>;
    using IdFn = std::function<std::string()>;

    RelayFallback(std::string selfId, SendFn send, IdFn newId, int ttl = 3, size_t seenCapacity = 512)
        : self_(std::move(selfId)), send_(std::move(send)), newId_(std::move(newId)), ttl_(ttl), seenCap_(seenCapacity) {}

    void directPeerJoined(const std::string& id) { direct_.insert(id); }
    void directPeerLeft(const std::string& id) { direct_.erase(id); }
    bool isDirect(const std::string& id) const { return direct_.count(id) > 0; }

    /// Sends to `to`: directly if connected, otherwise broadcast through every direct peer.
    /// Returns false when there is nobody to send through.
    bool send(const std::string& to, const std::string& type, const Json& data) {
        Json env = Json::object();
        env.set("id", newId_());
        env.set("ttl", ttl_);
        env.set("from", self_);
        env.set("to", to);
        env.set("type", type);
        env.set("data", data);
        markSeen(env.get("id").asString());
        if (isDirect(to)) {
            send_(to, env);
            return true;
        }
        if (direct_.empty()) return false;
        for (auto& id : direct_) send_(id, env);
        return true;
    }

    /// Feed envelopes received on the carrier action. `viaPeer` is the direct peer that delivered it.
    void receive(const std::string& viaPeer, const Json& env) {
        if (!env.isObject() || !env.get("id").isString() || !env.get("to").isString() || !env.get("from").isString()) return;
        const std::string id = env.get("id").asString();
        if (!markSeen(id)) return; // duplicate
        const std::string to = env.get("to").asString();
        if (to == self_) {
            if (onDeliver) onDeliver(env.get("from").asString(), env.get("type").asString(), env.get("data"));
            return;
        }
        int ttl = static_cast<int>(env.get("ttl").asInt());
        if (ttl <= 1) return;
        Json fwd = env;
        fwd.set("ttl", ttl - 1);
        if (isDirect(to)) {
            send_(to, fwd);
            return;
        }
        for (auto& peer : direct_)
            if (peer != viaPeer) send_(peer, fwd);
    }

    DeliverFn onDeliver;

private:
    bool markSeen(const std::string& id) {
        if (!seen_.insert(id).second) return false;
        seenOrder_.push_back(id);
        while (seenOrder_.size() > seenCap_) {
            seen_.erase(seenOrder_.front());
            seenOrder_.pop_front();
        }
        return true;
    }
    std::string self_;
    SendFn send_;
    IdFn newId_;
    int ttl_;
    size_t seenCap_;
    std::set<std::string> direct_;
    std::set<std::string> seen_;
    std::deque<std::string> seenOrder_;
};

// ===================================================================== backend failover

/// Keeps a room alive across signaling-backend failures: when every relay of the current strategy
/// fails ("relay-failed"), it leaves and rejoins with the other strategy (nostr <-> mqtt), then calls
/// `setup` again so actions and handlers can be re-registered on the new Room.
class ResilientRoom {
public:
    using SetupFn = std::function<void(Room&, SignalingStrategy)>;

    ResilientRoom(Client& client, std::string roomId, SetupFn setup)
        : client_(client), roomId_(std::move(roomId)), setup_(std::move(setup)) {}

    bool join() {
        // The relay list configured on the client belongs to its current strategy: remember it for switching back.
        relayUrls.emplace(client_.config().strategy, client_.config().relay.urls);
        room_ = std::make_shared<Room>(client_);
        attach();
        if (!room_->join(roomId_)) return false;
        return true;
    }

    /// Call from the game loop (instead of Room::update()).
    void update() {
        if (switchPending_) {
            switchPending_ = false;
            strategy_ = strategy_ == SignalingStrategy::Nostr ? SignalingStrategy::MQTT : SignalingStrategy::Nostr;
            auto urls = relayUrls.find(strategy_);
            client_.setStrategy(strategy_, urls != relayUrls.end() ? urls->second : std::vector<std::string>());
            room_->leave();
            room_ = std::make_shared<Room>(client_);
            attach();
            room_->join(roomId_);
            if (onSwitch) onSwitch(strategy_);
        }
        if (room_) room_->update();
    }

    Room& room() { return *room_; }
    SignalingStrategy strategy() const { return strategy_; }
    std::function<void(SignalingStrategy)> onSwitch;
    /// Relay URLs per strategy (Nostr relays / MQTT brokers); a missing or empty entry means the defaults. The URLs
    /// the client was configured with are recorded for its starting strategy by join().
    std::map<SignalingStrategy, std::vector<std::string>> relayUrls;

private:
    void attach() {
        strategy_ = client_.config().strategy;
        setup_(*room_, strategy_);
        room_->onError([this](const ErrorInfo& e) {
            if (e.code == "relay-failed") switchPending_ = true;
        });
    }
    Client& client_;
    std::string roomId_;
    SetupFn setup_;
    std::shared_ptr<Room> room_;
    SignalingStrategy strategy_ = SignalingStrategy::Nostr;
    bool switchPending_ = false;
};

} // namespace patterns
} // namespace wiistero
