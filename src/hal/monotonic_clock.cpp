#include "hal/monotonic_clock.h"

#include <time.h>

#include <cstdint>

namespace gateway::hal {

namespace {

constexpr std::uint64_t NS_PER_SECOND = 1'000'000'000U;

}  // namespace

std::uint64_t monotonic_now_ns() noexcept {
    timespec now{};
    // Cannot fail: the clock ID is fixed and the pointer is valid.
    static_cast<void>(::clock_gettime(CLOCK_MONOTONIC, &now));
    return (static_cast<std::uint64_t>(now.tv_sec) * NS_PER_SECOND) +
           static_cast<std::uint64_t>(now.tv_nsec);
}

}  // namespace gateway::hal
