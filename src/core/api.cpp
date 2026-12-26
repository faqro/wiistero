// Public API: Client, Room, Action, RequestAction.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "core/room_core.hpp"
#include "crypto/crypto.hpp"
#include "platform/platform.hpp"
#include "protocol/trystero.hpp"
#include "wiistero/spi/detached_thread.hpp"
#include "utils/util.hpp"
#include "wiistero/clock.hpp"
#include "wiistero/log.hpp"

namespace wiistero {

namespace detail {
std::shared_ptr<HttpCallbackQueue> makeHttpCallbackQueue();
void drainHttpCallbacks(const std::shared_ptr<HttpCallbackQueue>& q);
void clearHttpCallbacks(const std::shared_ptr<HttpCallbackQueue>& q);
} // namespace detail

namespace {
bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return !out.empty();
}

bool writeFile(const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(f);
}

std::string roomKey(const std::string& appId, const std::string& roomId) { return appId + "\n" + roomId; }
} // namespace

int64_t unixTime() { return util::unixSeconds(); }

void setClockOffset(int64_t seconds) { util::setClockOffset(seconds, true); }

// ------------------------------------------------------------------------ Client

Client::Client(WiisteroConfig config) : config_(std::move(config)) {}

Client::~Client() { shutdown(); }

bool Client::initialize() {
    if (initialized_) return true;
    if (config_.appId.empty()) {
        lastError_ = "appId is required";
        return false;
    }
    if (!platform::networkInit()) {
        lastError_ = "network initialization failed";
        return false;
    }
    // An explicit correction wins over learning one from relays (see ClockConfig).
    if (config_.clock.offsetSeconds != 0 || !config_.clock.syncFromRelays)
        util::setClockOffset(config_.clock.offsetSeconds, true);

    std::shared_ptr<UserIdentity> user;
    if (!config_.identityKey.empty()) {
        user = UserIdentity::import(config_.identityKey);
        if (!user) {
            lastError_ = "invalid identityKey (expected a Trystero user key)";
            platform::networkShutdown();
            return false;
        }
    } else if (config_.persistentIdentity &&
               (!config_.identityPath.empty() || config_.identityStorage.load || config_.identityStorage.save)) {
        std::string stored;
        bool have = false;
        if (config_.identityStorage.load) have = config_.identityStorage.load(stored);
        else if (!config_.identityPath.empty()) have = readFile(config_.identityPath, stored);
        if (have) {
            while (!stored.empty() && (stored.back() == '\n' || stored.back() == '\r' || stored.back() == ' '))
                stored.pop_back();
            user = UserIdentity::import(stored);
            if (!user) WLOG_WARN("stored identity is invalid; generating a new one");
        }
        if (!user) {
            user = UserIdentity::generate();
            if (user) {
                bool saved = false;
                if (config_.identityStorage.save) saved = config_.identityStorage.save(user->exportKey());
                else if (!config_.identityPath.empty()) saved = writeFile(config_.identityPath, user->exportKey());
                if (!saved) WLOG_WARN("could not persist the new identity; it will be ephemeral");
            }
        }
    } else {
        user = UserIdentity::generate();
    }
    if (!user) {
        lastError_ = "identity generation failed";
        platform::networkShutdown();
        return false;
    }
    user_ = user;

    httpQueue_ = detail::makeHttpCallbackQueue();
    engine_ = std::make_shared<detail::Engine>(config_.useWorkerThread);
    engine_->start();
    initialized_ = true;
    return true;
}

bool Client::isInitialized() const { return initialized_; }

std::shared_ptr<Room> Client::joinRoom(const std::string& roomId) {
    auto room = std::make_shared<Room>(*this);
    if (!room->join(roomId)) return nullptr;
    return room;
}

std::shared_ptr<Room> Client::reconnectWithStrategy(const std::shared_ptr<Room>& room, SignalingStrategy strategy) {
    if (!room) return nullptr;
    std::string roomId = room->roomId();
    room->leave();
    config_.strategy = strategy;
    return joinRoom(roomId);
}

std::shared_ptr<Room> Client::reconnectWithStrategy(const std::shared_ptr<Room>& room, SignalingStrategy strategy,
                                                    std::vector<std::string> relayUrls) {
    if (!room) return nullptr;
    std::string roomId = room->roomId();
    room->leave();
    setStrategy(strategy, std::move(relayUrls));
    return joinRoom(roomId);
}

void Client::update() {
    if (!initialized_) return;
    wiistero_thread::reapFinished(); // frees finished helper threads (a no-op unless the platform joins detached threads)
    if (!engine_->hasWorker()) engine_->runOnce(0);
    detail::drainHttpCallbacks(httpQueue_);
    std::vector<Room*> rooms;
    {
        std::lock_guard<std::mutex> l(roomsMutex_);
        rooms = rooms_;
    }
    for (Room* r : rooms) r->update();
}

void Client::shutdown() {
    if (!initialized_) return;
    std::vector<Room*> rooms;
    {
        std::lock_guard<std::mutex> l(roomsMutex_);
        rooms = rooms_;
    }
    for (Room* r : rooms) r->leave();
    engine_->stop();
    engine_.reset();
    detail::clearHttpCallbacks(httpQueue_);
    httpQueue_.reset();
    initialized_ = false;
    platform::networkShutdown();
}

// ------------------------------------------------------------------------- Room

Room::Room(Client& client) : shared_(std::make_shared<detail::RoomShared>()), client_(client) {}

Room::~Room() { leave(); }

bool Room::join(const std::string& roomId) {
    if (!client_.initialized_) return false;
    if (shared_->joined) return false;
    if (roomId.empty()) return false;
    const WiisteroConfig& cfg = client_.config_;
    std::string key = roomKey(cfg.appId, roomId);
    {
        std::lock_guard<std::mutex> l(client_.roomsMutex_);
        if (client_.joinedKeys_.count(key)) {
            WLOG_ERROR("already joined room \"%s\" for appId \"%s\"", roomId.c_str(), cfg.appId.c_str());
            return false;
        }
        client_.joinedKeys_.insert(key);
        client_.rooms_.push_back(this);
    }
    auto fail = [&] {
        std::lock_guard<std::mutex> l(client_.roomsMutex_);
        client_.joinedKeys_.erase(key);
        client_.rooms_.erase(std::remove(client_.rooms_.begin(), client_.rooms_.end(), this), client_.rooms_.end());
        return false;
    };

    auto endpoint = protocol::EndpointIdentity::generate();
    if (!endpoint) return fail();

    shared_->maxQueuedMessages = cfg.limits.maxQueuedMessages;
    shared_->roomId = roomId;
    shared_->engine = client_.engine_;
    shared_->self.peerId = endpoint->peerId;
    shared_->self.userId = client_.user_->userId();
    shared_->self.roomId = roomId;
    shared_->self.persistentIdentity =
        cfg.persistentIdentity && (!cfg.identityPath.empty() || cfg.identityStorage.load || !cfg.identityKey.empty());

    auto core = std::make_shared<detail::RoomCore>(*client_.engine_, cfg, roomId, shared_, endpoint, client_.user_);
    std::vector<std::shared_ptr<detail::ActionCore>> actions;
    std::vector<std::shared_ptr<detail::RequestCore>> requests;
    {
        std::lock_guard<std::mutex> l(shared_->mutex);
        shared_->core = core;
        for (auto& kv : shared_->actions) actions.push_back(kv.second);
        for (auto& kv : shared_->requests) requests.push_back(kv.second);
    }
    shared_->joined = true;
    // Actions created before join() are registered once the core is running.
    client_.engine_->post([core, actions, requests] {
        core->start();
        for (auto& a : actions) core->registerAction(a);
        for (auto& r : requests) core->registerRequest(r);
    });
    return true;
}

void Room::leave() {
    if (!shared_ || !shared_->joined.exchange(false)) return;
    auto core = shared_->core;
    auto engine = shared_->engine;
    std::string key = roomKey(client_.config_.appId, shared_->roomId);
    if (core && engine) {
        auto done = std::make_shared<std::atomic<bool>>(false);
        engine->post([core, done] { core->leave([done] { *done = true; }); });
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!*done && std::chrono::steady_clock::now() < deadline) {
            if (engine->hasWorker()) platform::sleepMs(2);
            else engine->runOnce(2);
        }
    }
    core.reset(); // drop the local reference too, so the last one is released on the engine thread below
    {
        std::lock_guard<std::mutex> l(client_.roomsMutex_);
        client_.joinedKeys_.erase(key);
        client_.rooms_.erase(std::remove(client_.rooms_.begin(), client_.rooms_.end(), this), client_.rooms_.end());
    }
    {
        // RoomCore owns a strong reference to RoomShared, so RoomShared must not keep the core once the room has left, or neither is
        // ever freed. The core finishes its teardown on its own (see RoomCore::leave); its last reference is released on the engine thread.
        std::shared_ptr<detail::RoomCore> released;
        {
            std::lock_guard<std::mutex> l(shared_->mutex);
            released = std::move(shared_->core);
            shared_->core.reset();
        }
        if (released && engine) engine->post([released = std::move(released)]() mutable { released.reset(); });
    }
    std::lock_guard<std::mutex> l(shared_->mutex);
    shared_->events.clear();
    shared_->queuedMessages = 0;
}

bool Room::isConnected() const { return shared_ && shared_->joined; }

const std::string& Room::roomId() const { return shared_->roomId; }

std::string Room::getPeerId() const { return shared_->self.peerId; }
std::string Room::getUserId() const { return shared_->self.userId; }
SelfInfo Room::getSelf() const { return shared_->self; }

std::vector<std::string> Room::getPeers() const {
    std::lock_guard<std::mutex> l(shared_->mutex);
    std::vector<std::string> ids;
    for (auto& p : shared_->peers) ids.push_back(p.peerId);
    return ids;
}

std::vector<PeerInfo> Room::getPeerInfos() const {
    std::lock_guard<std::mutex> l(shared_->mutex);
    return shared_->peers;
}

std::map<std::string, std::vector<std::string>> Room::getUsers() const {
    std::lock_guard<std::mutex> l(shared_->mutex);
    std::map<std::string, std::vector<std::string>> users;
    for (auto& p : shared_->peers)
        if (p.userId != shared_->self.userId) users[p.userId].push_back(p.peerId);
    return users;
}

void Room::ping(const std::string& peerId, std::function<void(const Status&, uint32_t)> callback, uint32_t timeoutMs) {
    auto shared = shared_;
    auto fail = [&](const char* m) {
        if (callback) callback(Status::failure(ErrorKind::Disconnected, m), 0);
    };
    if (!shared->joined || !shared->core) return fail("room left");
    auto core = shared->core;
    shared->engine->post([core, shared, peerId, callback, timeoutMs] {
        core->ping(peerId, timeoutMs, [shared, callback](const Status& s, uint32_t ms) {
            shared->pushControl([callback, s, ms] {
                if (callback) callback(s, ms);
            });
        });
    });
}

Action Room::makeAction(const std::string& name) {
    if (!protocol::ActionWire::validType(name) || name.rfind("@_", 0) == 0) return Action();
    std::shared_ptr<detail::ActionCore> ac;
    bool created = false;
    {
        std::lock_guard<std::mutex> l(shared_->mutex);
        auto it = shared_->actions.find(name);
        if (it != shared_->actions.end()) {
            ac = it->second;
        } else if (shared_->requests.count(name)) {
            return Action(); // cannot redefine as a different kind
        } else {
            ac = std::make_shared<detail::ActionCore>();
            ac->name = name;
            ac->shared = shared_;
            shared_->actions[name] = ac;
            created = true;
        }
    }
    if (created && shared_->core) {
        auto core = shared_->core;
        shared_->engine->post([core, ac] { core->registerAction(ac); });
    }
    return Action(ac);
}

RequestAction Room::makeRequestAction(const std::string& name) {
    if (!protocol::ActionWire::validType(name) || name.rfind("@_", 0) == 0) return RequestAction();
    std::shared_ptr<detail::RequestCore> rc;
    bool created = false;
    {
        std::lock_guard<std::mutex> l(shared_->mutex);
        auto it = shared_->requests.find(name);
        if (it != shared_->requests.end()) {
            rc = it->second;
        } else if (shared_->actions.count(name)) {
            return RequestAction();
        } else {
            rc = std::make_shared<detail::RequestCore>();
            rc->name = name;
            rc->shared = shared_;
            shared_->requests[name] = rc;
            created = true;
        }
    }
    if (created && shared_->core) {
        auto core = shared_->core;
        shared_->engine->post([core, rc] { core->registerRequest(rc); });
    }
    return RequestAction(rc);
}

Unsubscribe Room::onPeerJoin(std::function<void(const PeerEvent&)> h) {
    return shared_->add(&detail::RoomShared::peerJoin, std::move(h));
}
Unsubscribe Room::onPeerLeave(std::function<void(const PeerEvent&)> h) {
    return shared_->add(&detail::RoomShared::peerLeave, std::move(h));
}
Unsubscribe Room::onUserJoin(std::function<void(const UserEvent&)> h) {
    return shared_->add(&detail::RoomShared::userJoin, std::move(h));
}
Unsubscribe Room::onUserLeave(std::function<void(const UserEvent&)> h) {
    return shared_->add(&detail::RoomShared::userLeave, std::move(h));
}
Unsubscribe Room::onError(std::function<void(const ErrorInfo&)> h) {
    return shared_->add(&detail::RoomShared::error, std::move(h));
}
Unsubscribe Room::onConnectionState(std::function<void(const ConnectionStateEvent&)> h) {
    return shared_->add(&detail::RoomShared::connState, std::move(h));
}
Unsubscribe Room::onRelayState(std::function<void(const RelayStateEvent&)> h) {
    return shared_->add(&detail::RoomShared::relayState, std::move(h));
}

void Room::update() {
    if (!shared_) return;
    if (client_.initialized_ && !client_.engine_->hasWorker() && shared_->joined) client_.engine_->runOnce(0);
    std::deque<detail::RoomShared::QueuedEvent> batch;
    {
        std::lock_guard<std::mutex> l(shared_->mutex);
        batch.swap(shared_->events);
        shared_->queuedMessages = 0;
        shared_->overflowReported = false;
    }
    for (auto& e : batch) e.fn();
}

// ------------------------------------------------------------------------ Action

const std::string& Action::name() const {
    static const std::string empty;
    return core_ ? core_->name : empty;
}

bool Action::send(const Payload& data, SendOptions options) {
    if (!core_) return false;
    auto shared = core_->shared.lock();
    if (!shared || !shared->joined || !shared->core) return false;
    protocol::WireSend ws;
    ws.type = core_->name;
    ws.data = data;
    ws.targets = options.targets;
    ws.explicitTargets = !options.targets.empty();
    ws.metadata = options.metadata;
    ws.cancel = options.cancel;
    if (options.onProgress) {
        auto cb = options.onProgress;
        auto metadata = options.metadata;
        ws.onProgress = [shared, cb, metadata](const std::string& peerId, double p) {
            PeerContext ctx;
            ctx.peerId = peerId;
            ctx.metadata = metadata;
            shared->pushControl([cb, ctx, p] { cb(p, ctx); });
        };
    }
    if (options.onComplete) {
        auto cb = options.onComplete;
        ws.onComplete = [shared, cb](const Status& s) { shared->pushControl([cb, s] { cb(s); }); };
    }
    auto core = shared->core;
    shared->engine->post([core, ws = std::move(ws)]() mutable { core->sendWire(std::move(ws)); });
    return true;
}

bool Action::send(const std::string& text, SendOptions o) { return send(Payload::fromText(text), std::move(o)); }
bool Action::send(const char* text, SendOptions o) { return send(Payload::fromText(text), std::move(o)); }
bool Action::send(const Json& v, SendOptions o) { return send(Payload::fromJson(v), std::move(o)); }
bool Action::send(const uint8_t* data, size_t len, SendOptions o) {
    return send(Payload::fromBinary(data, len), std::move(o));
}
bool Action::send(const Bytes& data, SendOptions o) { return send(Payload::fromBinary(data), std::move(o)); }

bool Action::sendTo(const std::string& peerId, const Payload& data, SendOptions o) {
    o.targets = {peerId};
    return send(data, std::move(o));
}
bool Action::sendTo(const std::string& peerId, const uint8_t* data, size_t len, SendOptions o) {
    return sendTo(peerId, Payload::fromBinary(data, len), std::move(o));
}
bool Action::sendTo(const std::string& peerId, const std::string& text, SendOptions o) {
    return sendTo(peerId, Payload::fromText(text), std::move(o));
}
bool Action::sendTo(const std::string& peerId, const Json& v, SendOptions o) {
    return sendTo(peerId, Payload::fromJson(v), std::move(o));
}

namespace {
void refreshAction(const std::shared_ptr<detail::ActionCore>& ac) {
    auto shared = ac->shared.lock();
    if (!shared || !shared->core || !shared->engine) return;
    auto core = shared->core;
    shared->engine->post([core, ac] { core->refreshAction(ac); });
}
} // namespace

Unsubscribe Action::onMessage(MessageHandler handler) {
    if (!core_) return [] {};
    uint64_t id;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        id = core_->nextId++;
        core_->handlers.emplace_back(id, std::move(handler));
    }
    refreshAction(core_);
    std::weak_ptr<detail::ActionCore> weak = core_;
    return [weak, id] {
        auto ac = weak.lock();
        if (!ac) return;
        {
            std::lock_guard<std::mutex> l(ac->mutex);
            ac->handlers.erase(std::remove_if(ac->handlers.begin(), ac->handlers.end(),
                                              [id](const auto& p) { return p.first == id; }),
                               ac->handlers.end());
        }
        refreshAction(ac);
    };
}

Unsubscribe Action::onBytes(RawHandler handler) {
    if (!core_) return [] {};
    uint64_t id;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        id = core_->nextId++;
        core_->rawHandlers.emplace_back(id, std::move(handler));
    }
    refreshAction(core_);
    std::weak_ptr<detail::ActionCore> weak = core_;
    return [weak, id] {
        auto ac = weak.lock();
        if (!ac) return;
        {
            std::lock_guard<std::mutex> l(ac->mutex);
            ac->rawHandlers.erase(std::remove_if(ac->rawHandlers.begin(), ac->rawHandlers.end(),
                                                 [id](const auto& p) { return p.first == id; }),
                                  ac->rawHandlers.end());
        }
        refreshAction(ac);
    };
}

void Action::onReceive(ReceiveGate gate) {
    if (!core_) return;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        core_->gate = std::move(gate);
    }
    refreshAction(core_);
}

void Action::setPayloadFilter(PayloadFilter filter) {
    if (!core_) return;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        core_->filter = std::move(filter);
    }
    refreshAction(core_);
}

Unsubscribe Action::onReceiveProgress(ProgressHandler handler) {
    if (!core_) return [] {};
    uint64_t id;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        id = core_->nextId++;
        core_->progressHandlers.emplace_back(id, std::move(handler));
    }
    refreshAction(core_);
    std::weak_ptr<detail::ActionCore> weak = core_;
    return [weak, id] {
        auto ac = weak.lock();
        if (!ac) return;
        std::lock_guard<std::mutex> l(ac->mutex);
        ac->progressHandlers.erase(std::remove_if(ac->progressHandlers.begin(), ac->progressHandlers.end(),
                                                  [id](const auto& p) { return p.first == id; }),
                                   ac->progressHandlers.end());
    };
}

// ---------------------------------------------------------------- RequestAction

bool RequestAction::request(const Payload& data, RequestOptions options, ResultCallback callback) {
    if (!core_) return false;
    auto shared = core_->shared.lock();
    if (!shared || !shared->joined || !shared->core || options.target.empty()) return false;
    auto core = shared->core;
    std::string name = core_->name;
    shared->engine->post([core, shared, name, data, options, callback]() mutable {
        core->sendRequest(name, data, options, [shared, callback](const RequestResult& r) {
            shared->pushControl([callback, r] {
                if (callback) callback(r);
            });
        });
    });
    return true;
}

void RequestAction::onRequest(RequestHandler handler) {
    if (!core_) return;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        core_->handler = std::move(handler);
    }
    auto shared = core_->shared.lock();
    if (!shared || !shared->core) return;
    auto core = shared->core;
    auto rc = core_;
    shared->engine->post([core, rc] { core->refreshRequest(rc); });
}

void RequestAction::onReceive(Action::ReceiveGate gate) {
    if (!core_) return;
    {
        std::lock_guard<std::mutex> l(core_->mutex);
        core_->gate = std::move(gate);
    }
    auto shared = core_->shared.lock();
    if (!shared || !shared->core) return;
    auto core = shared->core;
    auto rc = core_;
    shared->engine->post([core, rc] { core->refreshRequest(rc); });
}

} // namespace wiistero
