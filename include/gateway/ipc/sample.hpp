#ifndef TG_SAMPLE_HPP
#define TG_SAMPLE_HPP

#include <cstdint>

namespace gateway::ipc {

// One decoded signal value, as carried by the ring.
struct ST_Sample {
    std::uint64_t timestamp_ns{0U};  // CLOCK_MONOTONIC
    std::uint32_t signal_id{0U};
    std::uint32_t flags{0U};
    std::int64_t value_milli{0};  // Thousandths of the unit: 100.00 km/h is 100000
};

}  // namespace gateway::ipc

#endif  // TG_SAMPLE_HPP
