#include "gateway/ipc/broadcast_ring_writer.hpp"

#include <atomic>
#include <cstdint>

namespace gateway::ipc {

namespace {

constexpr std::uint32_t FLAGS_SHIFT = 32U;

}  // namespace

CL_Broadcast_Ring_Writer::CL_Broadcast_Ring_Writer(ST_Shm_Layout& layout) noexcept
    : layout_{&layout},
      next_index_{layout.header.write_index.load(std::memory_order_relaxed)} {}

void CL_Broadcast_Ring_Writer::publish(const ST_Sample& sample) noexcept {
    const std::uint64_t index = next_index_;
    ST_Ring_Slot& slot = layout_->slots[index % RING_CAPACITY];
    const std::uint64_t id_and_flags = static_cast<std::uint64_t>(sample.signal_id) |
                                       (static_cast<std::uint64_t>(sample.flags) << FLAGS_SHIFT);

    // Odd: being written. The fence keeps the payload stores after this store,
    // so a reader that copies any new word also sees that seq has changed.
    slot.seq.store((2U * index) + 1U, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);

    slot.payload[0U].store(sample.timestamp_ns, std::memory_order_relaxed);
    slot.payload[1U].store(id_and_flags, std::memory_order_relaxed);
    slot.payload[2U].store(static_cast<std::uint64_t>(sample.value_milli),
                           std::memory_order_relaxed);

    // Even: complete. Pairs with the acquire load in read_next().
    slot.seq.store((2U * index) + 2U, std::memory_order_release);

    next_index_ = index + 1U;
    layout_->header.write_index.store(next_index_, std::memory_order_release);
}

}  // namespace gateway::ipc
