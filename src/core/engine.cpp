#include <chrono>

#include "core/room_core.hpp"
#include "utils/util.hpp"

namespace wiistero {
namespace detail {

Engine::Engine(bool useWorker) : useWorker_(useWorker) {}

Engine::~Engine() { stop(); }

void Engine::start() {
    if (running_.exchange(true)) return;
    if (useWorker_) thread_ = std::thread([this] { loop(); });
}

void Engine::stop() {
    if (!running_.exchange(false)) return;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Engine::loop() {
    while (running_) runOnce(5);
}

void Engine::post(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.push_back(std::move(fn));
    }
    cv_.notify_one();
}

uint64_t Engine::schedule(uint64_t delayMs, std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t id = nextTimerId_++;
    timers_.push_back({id, util::nowMs() + delayMs, std::move(fn)});
    return id;
}

void Engine::cancel(uint64_t timerId) {
    if (!timerId) return;
    std::lock_guard<std::mutex> lock(mutex_);
    timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [timerId](const Timer& t) { return t.id == timerId; }),
                  timers_.end());
    cancelledWhileFiring_.insert(timerId);
}

uint64_t Engine::nowMs() const { return util::nowMs(); }

uint64_t Engine::addTicker(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t id = nextTickerId_++;
    tickers_.emplace_back(id, std::move(fn));
    tickersVersion_++;
    return id;
}

void Engine::removeTicker(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    tickers_.erase(std::remove_if(tickers_.begin(), tickers_.end(), [id](const auto& p) { return p.first == id; }),
                   tickers_.end());
    tickersVersion_++;
}

void Engine::runOnce(uint32_t waitMs) {
    std::lock_guard<std::mutex> run(runMutex_);
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (tasks_.empty() && waitMs > 0) cv_.wait_for(lock, std::chrono::milliseconds(waitMs));
        taskBatch_.swap(tasks_);
    }
    for (auto& t : taskBatch_) t();
    taskBatch_.clear();

    due_.clear();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        uint64_t now = util::nowMs();
        size_t keep = 0;
        for (size_t i = 0; i < timers_.size(); i++) {
            if (timers_[i].due <= now) {
                due_.push_back(std::move(timers_[i]));
            } else {
                if (keep != i) timers_[keep] = std::move(timers_[i]);
                keep++;
            }
        }
        timers_.erase(timers_.begin() + static_cast<std::ptrdiff_t>(keep), timers_.end());
        cancelledWhileFiring_.clear();
    }
    if (!due_.empty()) {
        std::sort(due_.begin(), due_.end(), [](const Timer& a, const Timer& b) { return a.due < b.due; });
        for (auto& t : due_) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (cancelledWhileFiring_.count(t.id)) continue;
            }
            t.fn();
        }
        due_.clear();
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshotVersion_ != tickersVersion_) {
            tickSnapshot_.clear();
            for (auto& p : tickers_) tickSnapshot_.push_back(p.second);
            snapshotVersion_ = tickersVersion_;
        }
    }
    for (auto& f : tickSnapshot_) f();
}

} // namespace detail
} // namespace wiistero
