#ifndef TG_RING_TEST_SAMPLES_HPP
#define TG_RING_TEST_SAMPLES_HPP

#include "gateway/ipc/sample.hpp"

#include <cstdint>

namespace gateway::test {

constexpr std::uint32_t LAST_SAMPLE_FLAG = 1U;

// The other fields are a checksum of the index, so a mix of two samples is detected.
inline ipc::ST_Sample make_sample(std::uint64_t index, std::uint32_t flags = 0U) {
    std::uint64_t hash = (index + 1U) * 0x9E37'79B9'7F4A'7C15U;
    hash ^= hash >> 29U;
    return ipc::ST_Sample{index, static_cast<std::uint32_t>(hash >> 32U), flags,
                          static_cast<std::int64_t>(hash)};
}

inline bool is_intact(const ipc::ST_Sample& sample) {
    const ipc::ST_Sample expected = make_sample(sample.timestamp_ns);
    return (sample.signal_id == expected.signal_id) && (sample.value_milli == expected.value_milli);
}

}  // namespace gateway::test

#endif  // TG_RING_TEST_SAMPLES_HPP
