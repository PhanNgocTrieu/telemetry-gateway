#ifndef TG_TIMER_H
#define TG_TIMER_H

#include "hal/unique_fd.h"

#include <cstdint>

namespace gateway::hal {

// A timerfd for the event loop. It uses CLOCK_MONOTONIC.
class CL_Timer final {
public:
    CL_Timer() noexcept;

    // False if the system could not create the timer.
    bool is_valid() const noexcept;
    int fd() const noexcept;

    // Each of these replaces the previous setting. Zero delays are raised to
    // 1 ns, because zero would stop the timer. False on a system error.
    bool start_once(std::uint64_t delay_ns) noexcept;
    bool start_periodic(std::uint64_t period_ns) noexcept;
    bool stop() noexcept;

    // Call when the timer fires, or the loop wakes up again at once. Returns
    // the number of periods since the last call, 0 if it has not fired.
    std::uint64_t acknowledge() noexcept;

private:
    bool set(std::uint64_t delay_ns, std::uint64_t period_ns) noexcept;

    CL_Unique_Fd fd_;
};

}  // namespace gateway::hal

#endif  // TG_TIMER_H
