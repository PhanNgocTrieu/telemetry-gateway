#include "gateway/ipc/broadcast_ring_reader.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>

namespace gateway::ipc {

namespace {

constexpr std::uint32_t FLAGS_SHIFT = 32U;
constexpr std::uint64_t ID_MASK = 0xFFFF'FFFFU;
constexpr std::uint64_t RESUME_DISTANCE = RING_CAPACITY / 2U;

// Keeps read_next() bounded, even if the writer overtakes it again and again.
constexpr std::uint32_t MAX_ATTEMPTS = 4U;

}  // namespace

CL_Broadcast_Ring_Reader::CL_Broadcast_Ring_Reader(const ST_Shm_Layout& layout) noexcept
    : layout_{&layout}, position_{layout.header.write_index.load(std::memory_order_acquire)} {}

std::optional<ST_Sample> CL_Broadcast_Ring_Reader::read_next() noexcept {
    for (std::uint32_t attempt = 0U; attempt < MAX_ATTEMPTS; ++attempt) {
        const ST_Ring_Slot& slot = layout_->slots[position_ % RING_CAPACITY];
        const std::uint64_t complete_seq = (2U * position_) + 2U;

        // Pairs with the last seq store in publish().
        const std::uint64_t seq_before = slot.seq.load(std::memory_order_acquire);
        if (seq_before < complete_seq) {
            return std::nullopt;
        }

        std::uint64_t seq_after = seq_before;
        if (seq_before == complete_seq) {
            const std::uint64_t timestamp_ns = slot.payload[0U].load(std::memory_order_relaxed);
            const std::uint64_t id_and_flags = slot.payload[1U].load(std::memory_order_relaxed);
            const std::uint64_t value = slot.payload[2U].load(std::memory_order_relaxed);

            // Pairs with the fence in publish(): if any word above came from a
            // newer sample, this load sees the changed seq.
            std::atomic_thread_fence(std::memory_order_acquire);
            seq_after = slot.seq.load(std::memory_order_relaxed);
            if (seq_after == complete_seq) {
                ++position_;
                return ST_Sample{timestamp_ns, static_cast<std::uint32_t>(id_and_flags & ID_MASK),
                                 static_cast<std::uint32_t>(id_and_flags >> FLAGS_SHIFT),
                                 static_cast<std::int64_t>(value)};
            }
        }
        skip_overwritten(seq_after);
    }
    return std::nullopt;
}

std::uint64_t CL_Broadcast_Ring_Reader::missed_count() const noexcept {
    return missed_count_;
}

void CL_Broadcast_Ring_Reader::skip_overwritten(std::uint64_t observed_seq) noexcept {
    // write_index may look older than the seq we just saw, because the two are
    // not ordered for a reader. seq / 2 is the number of samples completed when
    // that seq was stored, so the larger value is always at least one full lap
    // ahead and the position can only move forward.
    const std::uint64_t completed = std::max(
        layout_->header.write_index.load(std::memory_order_acquire), observed_seq / 2U);
    const std::uint64_t resume_at = completed - RESUME_DISTANCE;
    missed_count_ += resume_at - position_;
    position_ = resume_at;
}

}  // namespace gateway::ipc
