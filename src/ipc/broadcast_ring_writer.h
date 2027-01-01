#ifndef TG_BROADCAST_RING_WRITER_H
#define TG_BROADCAST_RING_WRITER_H

#include "ipc/sample.h"
#include "ipc/shm_layout.h"

#include <cstdint>

namespace gateway::ipc {

// The only writer of a ring. It never waits and does not know its readers.
// The layout must outlive this object.
class CL_Broadcast_Ring_Writer final {
public:
    explicit CL_Broadcast_Ring_Writer(ST_Shm_Layout& layout) noexcept;

    // Overwrites the oldest sample when the ring is full.
    void publish(const ST_Sample& sample) noexcept;

private:
    ST_Shm_Layout* layout_;
    std::uint64_t next_index_;
};

}  // namespace gateway::ipc

#endif  // TG_BROADCAST_RING_WRITER_H
