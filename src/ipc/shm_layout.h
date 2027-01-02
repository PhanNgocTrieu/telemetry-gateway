#ifndef TG_SHM_LAYOUT_H
#define TG_SHM_LAYOUT_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gateway::ipc {

// A lock-based atomic would not work between processes.
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

constexpr std::uint64_t SHM_MAGIC = 0x5447'5348'4D53'4547U;  // "TGSHMSEG"
constexpr std::uint64_t SHM_VERSION = 2U;                    // Increase on any layout change
constexpr std::string_view DEFAULT_SHM_NAME = "/telemetry_gateway";
constexpr std::size_t CACHE_LINE_SIZE = 64U;
constexpr std::size_t RING_CAPACITY = 1024U;
constexpr std::size_t PAYLOAD_WORDS = 3U;  // timestamp_ns, signal ID and flags, value

// magic and version must stay the first two words in every version, so that
// any reader can recognise a layout it does not support.
struct alignas(CACHE_LINE_SIZE) ST_Shm_Header {
    std::atomic<std::uint64_t> magic{0U};  // Stored last; zero means not ready
    std::atomic<std::uint64_t> version{0U};
    std::atomic<std::uint64_t> slot_size{0U};
    std::atomic<std::uint64_t> capacity{0U};
    std::atomic<std::uint64_t> generation{0U};
    std::atomic<std::uint64_t> heartbeat_ns{0U};
    alignas(CACHE_LINE_SIZE) std::atomic<std::uint64_t> write_index{0U};
    // CAN frame counters, updated together with the heartbeat.
    alignas(CACHE_LINE_SIZE) std::atomic<std::uint64_t> rejected_count{0U};
    std::atomic<std::uint64_t> lost_count{0U};
    std::atomic<std::uint64_t> dropped_count{0U};
};

struct alignas(CACHE_LINE_SIZE) ST_Ring_Slot {
    std::atomic<std::uint64_t> seq{0U};
    std::array<std::atomic<std::uint64_t>, PAYLOAD_WORDS> payload{};
};

struct ST_Shm_Layout {
    ST_Shm_Header header{};
    std::array<ST_Ring_Slot, RING_CAPACITY> slots{};
};

static_assert(sizeof(ST_Shm_Header) == (3U * CACHE_LINE_SIZE));
static_assert(sizeof(ST_Ring_Slot) == CACHE_LINE_SIZE);
static_assert(sizeof(ST_Shm_Layout) ==
              (sizeof(ST_Shm_Header) + (RING_CAPACITY * sizeof(ST_Ring_Slot))));

}  // namespace gateway::ipc

#endif  // TG_SHM_LAYOUT_H
