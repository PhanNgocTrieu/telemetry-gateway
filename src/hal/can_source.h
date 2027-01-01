#ifndef TG_CAN_SOURCE_H
#define TG_CAN_SOURCE_H

#include "core/can_frame.h"

#include <cstdint>

namespace gateway::hal {

enum class E_Can_Event : std::uint8_t {
    Nothing,            // No frame is waiting
    Frame,              // frame and timestamp_ns are set
    BusOff,             // The controller left the bus
    Restarted,          // The controller is back after bus-off
    ControllerProblem,  // Error counters changed level; see controller_status
    Failed              // The source is not usable, see system_error. Reopen it
};

struct ST_Can_Event {
    E_Can_Event type{E_Can_Event::Nothing};
    core::ST_Can_Frame frame{};
    std::uint64_t timestamp_ns{0U};
    std::uint8_t controller_status{0U};  // CAN_ERR_CRTL_* bits
    int system_error{0};
};

// Where CAN frames come from: a socket, or a fake in tests.
class CL_Can_Source {
public:
    virtual ~CL_Can_Source() noexcept = default;
    CL_Can_Source(const CL_Can_Source&) = delete;
    CL_Can_Source& operator=(const CL_Can_Source&) = delete;
    CL_Can_Source(CL_Can_Source&&) = delete;
    CL_Can_Source& operator=(CL_Can_Source&&) = delete;

    // Returns the next event. Never blocks.
    virtual ST_Can_Event read() noexcept = 0;

    // Frames the kernel dropped because they were not read in time.
    virtual std::uint64_t dropped_count() const noexcept = 0;

protected:
    CL_Can_Source() noexcept = default;
};

}  // namespace gateway::hal

#endif  // TG_CAN_SOURCE_H
