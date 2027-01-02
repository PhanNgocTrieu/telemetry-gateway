#ifndef TG_TELEMETRY_PIPELINE_H
#define TG_TELEMETRY_PIPELINE_H

#include "core/can_decoder.h"
#include "hal/can_source.h"
#include "ipc/broadcast_ring_writer.h"
#include "ipc/shm_layout.h"

#include <cstdint>

namespace gateway::app {

// Moves data from the CAN source to shared memory: read, decode, publish.
// It does not allocate memory. The source and layout must outlive it.
class CL_Telemetry_Pipeline final {
public:
    CL_Telemetry_Pipeline(hal::CL_Can_Source& source, ipc::ST_Shm_Layout& layout) noexcept;

    // Handles the waiting frames, up to a limit, so that a busy bus cannot
    // keep the event loop from its other work. Returns 0, or the errno value
    // if the source failed and must be reopened.
    int process_available() noexcept;

    // Call after the source was reopened.
    void on_source_reopened() noexcept;

    // Call from a timer, even without traffic: readers use it to tell a silent
    // bus from a dead daemon. Also publishes the counters.
    void beat(std::uint64_t now_ns) noexcept;

    std::uint64_t published_count() const noexcept;

private:
    void process_frame(const hal::ST_Can_Event& event) noexcept;

    hal::CL_Can_Source* source_;
    ipc::ST_Shm_Header* header_;
    ipc::CL_Broadcast_Ring_Writer writer_;
    core::CL_Can_Decoder decoder_{};
    std::uint64_t published_count_{0U};
};

}  // namespace gateway::app

#endif  // TG_TELEMETRY_PIPELINE_H
