// Detached threads that do not leak on platforms that can only reclaim a thread by joining it.
//
// On libogc (Wii) a thread's stack and control block are only released by pthread_join(), and newlib's
// pthread_detach() is unsupported (ENOSYS), so std::thread::detach() either throws or leaks ~67 KB per thread.
// With WIISTERO_DETACH_BY_JOIN defined (the Wii backend, src/platform/wii/platform.cmake), DetachedThread keeps the
// thread joinable, remembers when its body finished and joins finished threads whenever another is detached or
// reapFinished() is called. On every other platform (desktop, 3DS) it is a plain detach.
//
// libdatachannel's two detach() call sites are rewritten to use this class on the Wii
// (src/platform/common/patch_libdatachannel.cmake), so the header is self-contained and has no Wiistero dependencies.
#pragma once

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace wiistero_thread {

#if defined(WIISTERO_DETACH_BY_JOIN)

class Reaper {
public:
    static Reaper& instance() {
        static Reaper* r = new Reaper; // intentionally never destroyed: threads may outlive static destruction
        return *r;
    }

    void add(std::thread&& t, std::shared_ptr<std::atomic<bool>> done) {
        std::lock_guard<std::mutex> lock(mutex_);
        reapLocked();
        entries_.push_back(Entry{std::move(t), std::move(done)});
    }

    void reap() {
        std::lock_guard<std::mutex> lock(mutex_);
        reapLocked();
    }

    size_t pending() {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

private:
    struct Entry {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    void reapLocked() {
        for (size_t i = 0; i < entries_.size();) {
            if (entries_[i].done->load()) {
                entries_[i].thread.join(); // finished: returns immediately and frees the stack
                entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                i++;
            }
        }
    }

    std::mutex mutex_;
    std::vector<Entry> entries_;
};

/// Drop-in for `std::thread t(f, args...); ... t.detach();`.
class DetachedThread {
public:
    template <class F, class... A>
    explicit DetachedThread(F&& f, A&&... a) : done_(std::make_shared<std::atomic<bool>>(false)) {
        auto done = done_;
        auto call = std::make_tuple(std::decay_t<F>(std::forward<F>(f)), std::decay_t<A>(std::forward<A>(a))...);
        thread_ = std::thread([done, call = std::move(call)]() mutable {
            std::apply([](auto&& fn, auto&&... args) { fn(std::move(args)...); }, std::move(call));
            done->store(true);
        });
    }

    DetachedThread(const DetachedThread&) = delete;
    DetachedThread& operator=(const DetachedThread&) = delete;
    ~DetachedThread() {
        if (thread_.joinable()) std::terminate(); // same contract as std::thread
    }

    bool joinable() const { return thread_.joinable(); }
    void join() { thread_.join(); }
    void detach() { Reaper::instance().add(std::move(thread_), done_); }

private:
    std::thread thread_;
    std::shared_ptr<std::atomic<bool>> done_;
};

inline void reapFinished() { Reaper::instance().reap(); }

#else

class DetachedThread {
public:
    template <class F, class... A>
    explicit DetachedThread(F&& f, A&&... a) : thread_(std::forward<F>(f), std::forward<A>(a)...) {}
    DetachedThread(const DetachedThread&) = delete;
    DetachedThread& operator=(const DetachedThread&) = delete;
    bool joinable() const { return thread_.joinable(); }
    void join() { thread_.join(); }
    void detach() { thread_.detach(); }

private:
    std::thread thread_;
};

inline void reapFinished() {}

#endif

} // namespace wiistero_thread
