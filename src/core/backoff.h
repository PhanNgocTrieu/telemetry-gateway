#ifndef TG_BACKOFF_H
#define TG_BACKOFF_H

#include <algorithm>
#include <cstdint>

namespace gateway::core {

// Delays between retries: each is twice the previous one, up to a maximum.
class CL_Backoff final {
public:
    constexpr CL_Backoff(std::uint64_t first_ns, std::uint64_t maximum_ns) noexcept
        : first_ns_{first_ns}, maximum_ns_{maximum_ns}, next_ns_{first_ns} {}

    std::uint64_t next_delay_ns() noexcept {
        const std::uint64_t delay_ns = next_ns_;
        next_ns_ = std::min(next_ns_ * 2U, maximum_ns_);
        return delay_ns;
    }

    // Call after a success.
    void reset() noexcept { next_ns_ = first_ns_; }

private:
    std::uint64_t first_ns_;
    std::uint64_t maximum_ns_;
    std::uint64_t next_ns_;
};

}  // namespace gateway::core

#endif  // TG_BACKOFF_H
