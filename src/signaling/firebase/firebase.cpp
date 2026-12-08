#include <algorithm>
#include <cctype>
#include <set>

#include "platform/platform.hpp"
#include "signaling/http_client.hpp"
#include "signaling/relay.hpp"
#include "utils/util.hpp"
#include "wiistero/json.hpp"
#include "wiistero/log.hpp"
#include "wiistero/spi/detached_thread.hpp"

namespace wiistero {
namespace signaling {

namespace {

// Trystero's "@trystero-p2p/firebase" strategy over the Realtime Database's REST API (the JavaScript SDK uses the database's
// own WebSocket protocol; the REST streaming endpoints expose the same data):
//
//   <root>/<roomTopic>/<pushId>/_              a peer's presence: its announcement, written once (Trystero keeps it alive with
//                                              onDisconnect().remove(), which REST cannot do: a peer removes it when it leaves)
//   <root>/<roomTopic>/<selfTopic>/<sender>/<pushId>   a signal (offer/answer/candidate string) for the peer owning <selfTopic>
//
//   GET  <path>.json  with Accept: text/event-stream   a stream of `put`/`patch` events: the first one (path "/") is the
//                                                      current content, later ones are changes; `keep-alive` every ~30 s
//   POST <path>.json  body JSON -> {"name":"<pushId>"} (Firebase's push())      PUT / DELETE <path>.json
//
// The room's content is watched through a stream of the room node (presences, like onChildAdded) and the peer's own signal node
// (each new signal is delivered, then deleted, like Trystero does).
constexpr uint64_t kRetryMinMs = 3000;
constexpr uint64_t kRetryMaxMs = 60000;
constexpr uint64_t kWriteWarnIntervalMs = 30000;
constexpr size_t kMaxNullLeaves = 64;

bool validPeerId(const std::string& id) {
    if (id.size() != 20) return false;
    for (unsigned char c : id)
        if (!std::isalnum(c)) return false;
    return true;
}

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < path.size()) {
        size_t next = path.find('/', pos);
        if (next == std::string::npos) next = path.size();
        if (next > pos) out.push_back(path.substr(pos, next - pos));
        pos = next + 1;
    }
    return out;
}

// Applies a `put` at `segs` to the mirrored tree. A null value is stored as JSON null and treated as absent.
void applyPut(Json& tree, const std::vector<std::string>& segs, const Json& value) {
    if (segs.empty()) {
        tree = value.isObject() ? value : Json::object();
        return;
    }
    Json* cur = &tree;
    for (size_t i = 0; i + 1 < segs.size(); i++) {
        Json* next = cur->find(segs[i]);
        if (!next || !next->isObject()) {
            cur->set(segs[i], Json::object());
            next = cur->find(segs[i]);
        }
        cur = next;
    }
    cur->set(segs.back(), value);
}

size_t countNulls(const Json& j) {
    size_t n = 0;
    for (auto& m : j.members()) {
        if (m.second.isNull()) n++;
        else if (m.second.isObject()) n += countNulls(m.second);
    }
    return n;
}

Json pruneNulls(const Json& j) {
    Json out = Json::object();
    for (auto& m : j.members()) {
        if (m.second.isNull()) continue;
        if (m.second.isObject()) {
            Json child = pruneNulls(m.second);
            if (child.size() > 0) out.set(m.first, std::move(child));
        } else {
            out.set(m.first, m.second);
        }
    }
    return out;
}

struct Stream {
    std::string topic;
    bool root = false;
    std::unique_ptr<HttpEventStream> http;
    Json tree = Json::object();
    bool synced = false;
    bool wasOpen = false;
    std::set<std::string> delivered;
    uint64_t retryAt = 0;
    uint64_t retryMs = kRetryMinMs;
};

class FirebaseRelay : public Relay {
public:
    FirebaseRelay(const std::string& databaseUrl, std::string rootPath, std::string auth, std::string selfPeerId,
                  const TlsConfig& tls, bool autoReconnect)
        : Relay(databaseUrl, tls, autoReconnect), rootPath_(std::move(rootPath)), auth_(std::move(auth)),
          selfId_(std::move(selfPeerId)) {}

    ~FirebaseRelay() override { cleanup(); }

    bool reannounceOnDisconnect() const override { return false; }

protected:
    bool useWebSocket() const override { return false; }

    void startTransport() override {
        if (!parseHttpUrl(url_, base_)) {
            warn("invalid Firebase database URL (expected http:// or https://): " + url_);
            markInitialFailure();
            setState(RelayState::Failed);
            return;
        }
        // The database URL may carry query parameters (the emulator's `?ns=<namespace>`); they go on every request.
        baseQuery_ = base_.query;
        requester_ = std::make_unique<HttpRequester>(base_, tls_);
        setState(RelayState::Connecting);
        openStreams();
    }

    void stopTransport() override {
        cleanup();
        for (auto& s : streams_)
            if (s.http) s.http->close();
        streams_.clear();
        if (requester_) requester_->close();
        requester_.reset();
        presenceKey_.clear();
        presenceSent_.clear();
        presencePending_ = false;
    }

    void sendSubscription() override {}
    void onSocketOpen() override {}
    void onSocketMessage(const std::string&, bool) override {}

    void onSubscriptionsChanged() override {
        for (auto it = announcements_.begin(); it != announcements_.end();) {
            if (std::find(topics_.begin(), topics_.end(), it->first) == topics_.end()) it = announcements_.erase(it);
            else ++it;
        }
    }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (!requester_ || topics_.size() < 2) return;
        const std::string& rootTopic = topics_.back();
        if (isAnnouncement) {
            if (topic != rootTopic) return;
            announcements_[topic] = payload;
            writePresence(payload);
        } else {
            send("POST", jsonPath(roomPath() + "/" + topic + "/" + selfId_), Json(payload).dump());
        }
    }

    void onPoll(uint64_t now) override {
        if (!refused_.empty()) {
            std::string why = std::move(refused_);
            refused_.clear();
            retire(why);
            return;
        }
        if (requester_) requester_->poll();
        for (auto& s : streams_) {
            if (s.http && s.http->isActive()) {
                s.http->poll();
            } else if (s.retryAt && now >= s.retryAt && started()) {
                s.retryAt = 0;
                openStream(s);
            }
        }
    }

private:
    std::string roomPath() const { return "/" + rootPath_ + "/" + topics_.back(); }

    // path + ".json" + query (the database's own parameters, then auth)
    std::string jsonPath(const std::string& path) const {
        std::string q = baseQuery_;
        if (!auth_.empty()) q += std::string(q.empty() ? "" : "&") + "auth=" + urlEncode(auth_);
        return path + ".json" + (q.empty() ? "" : "?" + q);
    }

    void openStreams() {
        streams_.clear();
        if (topics_.size() < 2) return;
        const std::string selfTopic = topics_.front(), rootTopic = topics_.back();
        streams_.resize(2);
        streams_[0].topic = selfTopic;
        streams_[0].root = false;
        streams_[1].topic = rootTopic;
        streams_[1].root = true;
        for (auto& s : streams_) openStream(s);
    }

    void openStream(Stream& s) {
        HttpUrl u = base_;
        u.path = s.root ? jsonPath(roomPath()) : jsonPath(roomPath() + "/" + s.topic);
        // jsonPath() already appended the query; split it back for HttpUrl.
        size_t q = u.path.find('?');
        u.query = q == std::string::npos ? std::string() : u.path.substr(q + 1);
        if (q != std::string::npos) u.path.resize(q);
        s.tree = Json::object();
        s.synced = false;
        s.delivered.clear();
        s.http = std::make_unique<HttpEventStream>(u, tls_);
        Stream* sp = &s;
        s.http->onOpen = [this, sp] {
            if (!sp->wasOpen) sp->wasOpen = true;
            sp->retryMs = kRetryMinMs;
            if (!everOpened()) {
                markOpened();
                setState(RelayState::Connected);
            }
        };
        s.http->onEvent = [this, sp](const std::string& event, const std::string& data) { handleEvent(*sp, event, data); };
        s.http->onClose = [this, sp](const std::string& reason) { handleClose(*sp, reason); };
        s.http->open();
    }

    void handleClose(Stream& s, const std::string& reason) {
        bool wasSynced = s.synced;
        s.synced = false;
        if (!s.wasOpen) markInitialFailure();
        if (reason.compare(0, 8, "HTTP 401") == 0 || reason.compare(0, 8, "HTTP 403") == 0) {
            if (refused_.empty()) refused_ = "Firebase refused access (check the database rules or relay.firebaseAuth): " + reason;
            return;
        }
        if (wasSynced || everOpened()) {
            markNotReady();
            setState(RelayState::Disconnected);
        } else {
            setState(RelayState::Failed);
        }
        warn("stream " + std::string(s.root ? "room" : "signal") + " ended: " + reason);
        if (autoReconnect_) {
            s.retryAt = util::nowMs() + s.retryMs;
            s.retryMs = std::min<uint64_t>(s.retryMs * 2, kRetryMaxMs);
        }
    }

    void handleEvent(Stream& s, const std::string& event, const std::string& data) {
        if (event == "keep-alive") return;
        if (event == "cancel" || event == "auth_revoked") {
            warn("stream " + event + ": " + data);
            if (s.http) s.http->close();
            handleClose(s, event);
            return;
        }
        if (event != "put" && event != "patch") return;
        Json msg;
        if (!Json::parse(data, msg) || !msg.isObject() || !msg.get("path").isString()) return;
        std::vector<std::string> segs = splitPath(msg.get("path").asString());
        const Json& value = msg.get("data");
        if (event == "put") {
            applyPut(s.tree, segs, value);
        } else if (value.isObject()) {
            for (auto& m : value.members()) {
                std::vector<std::string> child = segs;
                child.push_back(m.first);
                applyPut(s.tree, child, m.second);
            }
        }
        if (event == "put" && segs.empty() && !s.synced) s.synced = true;
        if (s.synced) scan(s);
        if (countNulls(s.tree) > kMaxNullLeaves) s.tree = pruneNulls(s.tree);
        checkReady();
    }

    void scan(Stream& s) {
        if (!handler_) return;
        if (s.root) {
            std::set<std::string> present;
            for (auto& m : s.tree.members()) {
                if (!m.second.isObject() || !m.second.has("_")) continue;
                present.insert(m.first);
                if (!s.delivered.insert(m.first).second) continue;
                const Json& payload = m.second.get("_");
                handler_(s.topic, payload.isString() ? payload.asString() : payload.dump());
            }
            for (auto it = s.delivered.begin(); it != s.delivered.end();) it = present.count(*it) ? std::next(it) : s.delivered.erase(it);
        } else {
            std::set<std::string> present;
            std::vector<std::pair<std::string, std::string>> consumed; // sender, push key
            std::vector<std::pair<std::string, std::string>> messages;
            for (auto& sender : s.tree.members()) {
                if (!sender.second.isObject() || !validPeerId(sender.first)) continue;
                for (auto& leaf : sender.second.members()) {
                    if (leaf.second.isNull()) continue;
                    std::string id = sender.first + "/" + leaf.first;
                    present.insert(id);
                    if (!s.delivered.insert(id).second) continue;
                    messages.emplace_back(id, leaf.second.isString() ? leaf.second.asString() : leaf.second.dump());
                    consumed.emplace_back(sender.first, leaf.first);
                }
            }
            for (auto it = s.delivered.begin(); it != s.delivered.end();) it = present.count(*it) ? std::next(it) : s.delivered.erase(it);
            for (auto& m : messages) handler_(s.topic, m.second);
            for (auto& c : consumed) send("DELETE", jsonPath(roomPath() + "/" + s.topic + "/" + c.first + "/" + c.second), "");
        }
    }

    void checkReady() {
        if (streams_.empty()) return;
        for (auto& s : streams_)
            if (!s.synced) return;
        markReady();
    }

    void writePresence(const std::string& payload) {
        Json value;
        if (!Json::parse(payload, value)) value = Json(payload);
        Json node = Json::object();
        node.set("_", value);
        std::string body = node.dump();
        if (presenceKey_.empty()) {
            if (presencePending_) return;
            presencePending_ = true;
            auto alive = alive_;
            std::weak_ptr<bool> weakAlive = alive;
            requester_->request("POST", jsonPath(roomPath()), body, [this, weakAlive, body](const HttpResult& r) {
                if (!weakAlive.lock()) return;
                presencePending_ = false;
                Json reply;
                if (r.ok && r.status / 100 == 2 && Json::parse(r.body, reply) && reply.get("name").isString()) {
                    presenceKey_ = reply.get("name").asString();
                    presenceSent_ = body;
                } else {
                    reportWrite(r);
                }
            });
        } else if (body != presenceSent_) {
            presenceSent_ = body;
            send("PUT", jsonPath(roomPath() + "/" + presenceKey_), body);
        }
    }

    void send(const std::string& method, const std::string& path, const std::string& body, int hops = 0) {
        if (!requester_) return;
        std::weak_ptr<bool> weakAlive = alive_;
        requester_->request(method, path, body, [this, weakAlive, method, path, body, hops](const HttpResult& r) {
            if (!weakAlive.lock()) return;
            if (r.ok && (r.status == 307 || r.status == 308) && hops < 2 && !r.location.empty()) {
                HttpUrl moved;
                if (parseHttpUrl(r.location, moved)) {
                    base_.host = moved.host;
                    base_.port = moved.port;
                    base_.secure = moved.secure;
                    requester_->retarget(base_);
                    send(method, path, body, hops + 1);
                    return;
                }
            }
            if (!r.ok || r.status / 100 != 2) reportWrite(r);
        });
    }

    void reportWrite(const HttpResult& r) {
        uint64_t now = util::nowMs();
        if (now - lastWriteWarnAt_ < kWriteWarnIntervalMs && lastWriteWarnAt_) return;
        lastWriteWarnAt_ = now;
        warn("write failed - " + (r.ok ? "HTTP " + std::to_string(r.status) + " " + r.body.substr(0, 120) : r.error));
    }

    // Best effort when the room is left: remove our presence and our signal inbox (Trystero does the same, and has onDisconnect
    // as a safety net that REST does not offer). Runs on a short-lived thread because the relay is destroyed right after.
    void cleanup() {
        if (cleanedUp_ || topics_.size() < 2 || base_.host.empty()) return;
        std::vector<std::string> paths;
        if (!presenceKey_.empty()) paths.push_back(jsonPath(roomPath() + "/" + presenceKey_));
        if (everOpened()) paths.push_back(jsonPath(roomPath() + "/" + topics_.front()));
        if (paths.empty()) return;
        cleanedUp_ = true;
        auto req = std::make_shared<HttpRequester>(base_, tls_);
        for (auto& p : paths) req->request("DELETE", p, "", nullptr);
        wiistero_thread::DetachedThread worker([req] {
            uint64_t start = util::nowMs();
            while (!req->idle() && util::elapsedMs(util::nowMs(), start) < 5000) {
                req->poll();
                platform::sleepMs(5);
            }
            req->close();
        });
        worker.detach();
    }

    std::string rootPath_, auth_, selfId_;
    HttpUrl base_;
    std::string baseQuery_;
    std::unique_ptr<HttpRequester> requester_;
    std::vector<Stream> streams_;
    std::string presenceKey_, presenceSent_;
    bool presencePending_ = false;
    bool cleanedUp_ = false;
    std::string refused_;
    uint64_t lastWriteWarnAt_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace

std::unique_ptr<Relay> makeFirebaseRelay(const std::string& databaseUrl, const std::string& rootPath, const std::string& auth,
                                         const std::string& selfPeerId, const TlsConfig& tls, bool autoReconnect) {
    return std::make_unique<FirebaseRelay>(databaseUrl, rootPath, auth, selfPeerId, tls, autoReconnect);
}

} // namespace signaling
} // namespace wiistero
