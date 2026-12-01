#pragma once

#include <cstdint>
#include <functional>

namespace wiistero {
namespace core {

/// Task and timer scheduling for the (single) networking thread. post() is thread-safe; schedule()
/// and cancel() must be called from the networking thread.
class Executor {
public:
    virtual ~Executor() = default;
    virtual void post(std::function<void()> fn) = 0;
    virtual uint64_t schedule(uint64_t delayMs, std::function<void()> fn) = 0;
    virtual void cancel(uint64_t timerId) = 0;
    virtual uint64_t nowMs() const = 0;
};

} // namespace core
} // namespace wiistero
