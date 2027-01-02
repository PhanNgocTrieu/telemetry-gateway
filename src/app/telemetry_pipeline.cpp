#include "app/telemetry_pipeline.h"

#include "ipc/sample.h"

#include <atomic>
#include <cerrno>
#include <cstdint>

namespace gateway::app {

namespace {

constexpr std::uint32_t MAX_EVENTS_PER_CALL = 64U;

}  // namespace

CL_Telemetry_Pipeline::CL_Telemetry_Pipeline(hal::CL_Can_Source& source,
                                             ipc::ST_Shm_Layout& layout) noexcept
    : source_{&source}, header_{&layout.header}, writer_{layout} {}

int CL_Telemetry_Pipeline::process_available() noexcept {
    for (std::uint32_t i = 0U; i < MAX_EVENTS_PER_CALL; ++i) {
        const hal::ST_Can_Event event = source_->read();
        switch (event.type) {
            case hal::E_Can_Event::Nothing:
                return 0;
            case hal::E_Can_Event::Failed:
                return (event.system_error != 0) ? event.system_error : EIO;
            case hal::E_Can_Event::Frame:
                process_frame(event);
                break;
            case hal::E_Can_Event::BusOff:
            case hal::E_Can_Event::Restarted:
            case hal::E_Can_Event::ControllerProblem:
                // For the fault detector, in M3.
                break;
        }
    }
    return 0;
}

void CL_Telemetry_Pipeline::on_source_reopened() noexcept {
    decoder_.restart_counter();
}

void CL_Telemetry_Pipeline::beat(std::uint64_t now_ns) noexcept {
    header_->rejected_count.store(decoder_.rejected_count(), std::memory_order_relaxed);
    header_->lost_count.store(decoder_.lost_count(), std::memory_order_relaxed);
    header_->dropped_count.store(source_->dropped_count(), std::memory_order_relaxed);
    header_->heartbeat_ns.store(now_ns, std::memory_order_release);
}

std::uint64_t CL_Telemetry_Pipeline::published_count() const noexcept {
    return published_count_;
}

void CL_Telemetry_Pipeline::process_frame(const hal::ST_Can_Event& event) noexcept {
    const core::ST_Decode_Result result = decoder_.decode(event.frame, event.timestamp_ns);
    if (result.status == core::E_Decode_Status::Ok) {
        writer_.publish(
            ipc::ST_Sample{event.timestamp_ns, result.signal_id, 0U, result.value_milli});
        ++published_count_;
    }
}

}  // namespace gateway::app
