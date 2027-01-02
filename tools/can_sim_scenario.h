#ifndef TG_CAN_SIM_SCENARIO_H
#define TG_CAN_SIM_SCENARIO_H

#include "core/can_frame.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace gateway::tools {

enum class E_Scenario : std::uint8_t { Normal, Overheat, Silence, Malformed, BadCrc, Burst };

// Names as in the README, for example "bad-crc".
std::optional<E_Scenario> parse_scenario(std::string_view name);

// Creates the frames of a scenario, one millisecond at a time. It has no
// randomness and reads no clock, so every run gives the same frames.
class CL_Can_Scenario final {
public:
    explicit CL_Can_Scenario(E_Scenario scenario);

    // Frames to send in the next millisecond. Often empty.
    std::vector<core::ST_Can_Frame> next_ms();

private:
    core::ST_Can_Frame next_speed_frame();
    core::ST_Can_Frame rpm_frame() const;
    core::ST_Can_Frame temperature_frame() const;
    core::ST_Can_Frame malformed_frame();
    bool is_due(std::uint64_t period_ns) const;

    E_Scenario scenario_;
    std::uint64_t now_ms_ = 0;
    std::uint64_t speed_frames_ = 0;
    std::uint64_t malformed_frames_ = 0;
    core::ST_Can_Frame last_speed_frame_{};
};

}  // namespace gateway::tools

#endif  // TG_CAN_SIM_SCENARIO_H
