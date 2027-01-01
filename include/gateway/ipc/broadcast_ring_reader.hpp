#ifndef TG_BROADCAST_RING_READER_HPP
#define TG_BROADCAST_RING_READER_HPP

#include "gateway/ipc/sample.hpp"
#include "gateway/ipc/shm_layout.hpp"

#include <cstdint>
#include <optional>

namespace gateway::ipc {

// An independent reader with its own position. It starts at the newest sample.
// The layout must outlive this object. Create a new reader for a new generation.
class CL_Broadcast_Ring_Reader final {
public:
    explicit CL_Broadcast_Ring_Reader(const ST_Shm_Layout& layout) noexcept;

    // Returns the next sample, or nothing if none is ready now. Never blocks.
    std::optional<ST_Sample> read_next() noexcept;

    // Samples that were overwritten before this reader could read them.
    std::uint64_t missed_count() const noexcept;

private:
    void skip_overwritten(std::uint64_t observed_seq) noexcept;

    const ST_Shm_Layout* layout_;
    std::uint64_t position_;
    std::uint64_t missed_count_{0U};
};

}  // namespace gateway::ipc

#endif  // TG_BROADCAST_RING_READER_HPP
