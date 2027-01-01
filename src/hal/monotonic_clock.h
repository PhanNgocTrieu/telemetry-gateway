#ifndef TG_MONOTONIC_CLOCK_H
#define TG_MONOTONIC_CLOCK_H

#include <cstdint>

namespace gateway::hal {

// CLOCK_MONOTONIC: comparable between processes, and not affected by time changes.
std::uint64_t monotonic_now_ns() noexcept;

}  // namespace gateway::hal

#endif  // TG_MONOTONIC_CLOCK_H
