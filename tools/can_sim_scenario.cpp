#include "can_sim_scenario.h"

#include "core/crc8.h"
#include "core/signals.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace gateway::tools {

namespace {

using core::BATTERY_TEMP;
using core::ENGINE_RPM;
using core::NS_PER_MS;
using core::ST_Can_Frame;
using core::VEHICLE_SPEED;

constexpr std::uint64_t MS_PER_SECOND = 1000;

// Drive cycle: speed up, hold, brake. 20 s each.
constexpr std::uint64_t PHASE_MS = 20 * MS_PER_SECOND;
constexpr std::uint64_t TOP_SPEED_RAW = 12'000;  // 120.00 km/h

// Silence: 5 s of traffic, then 5 s without.
constexpr std::uint64_t SILENCE_HALF_MS = 5 * MS_PER_SECOND;

// Overheat: one degree per temperature frame, from 45 up to 70 and back.
constexpr std::uint64_t OVERHEAT_LOW_C = 45;
constexpr std::uint64_t OVERHEAT_RANGE_C = 25;

constexpr std::uint64_t MALFORMED_PERIOD_MS = 100;
constexpr std::uint64_t BAD_CRC_EVERY = 5;  // Every fifth speed frame
constexpr std::uint64_t BURST_PERIOD_MS = 1;

std::uint64_t speed_raw(std::uint64_t now_ms) {
    const std::uint64_t in_phase = now_ms % PHASE_MS;
    switch ((now_ms / PHASE_MS) % 3U) {
        case 0:
            return (TOP_SPEED_RAW * in_phase) / PHASE_MS;
        case 1:
            return TOP_SPEED_RAW;
        default:
            return TOP_SPEED_RAW - ((TOP_SPEED_RAW * in_phase) / PHASE_MS);
    }
}

std::uint64_t engine_rpm(std::uint64_t now_ms) {
    struct ST_Gear {
        std::uint64_t below_speed_raw;
        std::uint64_t rpm_per_kmh;
    };
    constexpr std::array<ST_Gear, 5> GEARS = {
        {{2000, 150}, {4000, 75}, {6500, 46}, {9000, 33}, {UINT64_MAX, 27}}};
    constexpr std::uint64_t IDLE_RPM = 800;
    const std::uint64_t speed = speed_raw(now_ms);
    const auto* const gear = std::find_if(GEARS.begin(), GEARS.end(), [speed](const ST_Gear& item) {
        return speed < item.below_speed_raw;
    });
    return std::max(IDLE_RPM, (speed * gear->rpm_per_kmh) / 100U);
}

// Little-endian, as in README section 3.
ST_Can_Frame make_frame(const core::ST_Signal_Spec& spec, std::uint64_t raw) {
    ST_Can_Frame frame;
    frame.id = spec.can_id;
    frame.length = spec.frame_length;
    for (std::size_t i = 0; i < spec.raw_bytes; ++i) {
        frame.data[i] = static_cast<std::uint8_t>((raw >> (8U * i)) & 0xFFU);
    }
    return frame;
}

}  // namespace

std::optional<E_Scenario> parse_scenario(std::string_view name) {
    constexpr std::array<std::pair<std::string_view, E_Scenario>, 6> NAMES = {
        {{"normal", E_Scenario::Normal},
         {"overheat", E_Scenario::Overheat},
         {"silence", E_Scenario::Silence},
         {"malformed", E_Scenario::Malformed},
         {"bad-crc", E_Scenario::BadCrc},
         {"burst", E_Scenario::Burst}}};
    for (const auto& [known_name, scenario] : NAMES) {
        if (known_name == name) {
            return scenario;
        }
    }
    return std::nullopt;
}

CL_Can_Scenario::CL_Can_Scenario(E_Scenario scenario) : scenario_{scenario} {}

std::vector<ST_Can_Frame> CL_Can_Scenario::next_ms() {
    std::vector<ST_Can_Frame> frames;
    const bool is_silent =
        (scenario_ == E_Scenario::Silence) && (((now_ms_ / SILENCE_HALF_MS) % 2U) == 1U);
    if (!is_silent) {
        const bool is_burst = scenario_ == E_Scenario::Burst;
        const std::uint64_t burst_period_ns = BURST_PERIOD_MS * NS_PER_MS;
        if (is_due(is_burst ? burst_period_ns : VEHICLE_SPEED.period_ns)) {
            frames.push_back(next_speed_frame());
        }
        if (is_due(is_burst ? burst_period_ns : ENGINE_RPM.period_ns)) {
            frames.push_back(rpm_frame());
        }
        if (is_due(BATTERY_TEMP.period_ns)) {
            frames.push_back(temperature_frame());
        }
        if ((scenario_ == E_Scenario::Malformed) && is_due(MALFORMED_PERIOD_MS * NS_PER_MS)) {
            frames.push_back(malformed_frame());
        }
    }
    ++now_ms_;
    return frames;
}

ST_Can_Frame CL_Can_Scenario::next_speed_frame() {
    ST_Can_Frame frame = make_frame(VEHICLE_SPEED, speed_raw(now_ms_));
    frame.data[core::COUNTER_BYTE] =
        static_cast<std::uint8_t>(speed_frames_ % (core::MAX_COUNTER + 1U));
    core::CL_Crc8 crc;
    for (std::size_t i = 0; i < core::CRC_BYTE; ++i) {
        crc.update(frame.data[i]);
    }
    frame.data[core::CRC_BYTE] = crc.value();
    ++speed_frames_;
    if ((scenario_ == E_Scenario::BadCrc) && ((speed_frames_ % BAD_CRC_EVERY) == 0U)) {
        frame.data[core::CRC_BYTE] = static_cast<std::uint8_t>(crc.value() ^ 0xFFU);
    }
    last_speed_frame_ = frame;
    return frame;
}

ST_Can_Frame CL_Can_Scenario::rpm_frame() const {
    return make_frame(ENGINE_RPM, engine_rpm(now_ms_) * 4U);
}

ST_Can_Frame CL_Can_Scenario::temperature_frame() const {
    // Warms up from 25 to 40 degrees, one every 10 s.
    std::uint64_t celsius =
        std::min<std::uint64_t>(25U + (now_ms_ / (10U * MS_PER_SECOND)), 40U);
    if (scenario_ == E_Scenario::Overheat) {
        const std::uint64_t step =
            ((now_ms_ * NS_PER_MS) / BATTERY_TEMP.period_ns) % (2U * OVERHEAT_RANGE_C);
        celsius = OVERHEAT_LOW_C + std::min(step, (2U * OVERHEAT_RANGE_C) - step);
    }
    return make_frame(BATTERY_TEMP, celsius + 40U);
}

// Takes turns between every kind of frame the decoder must reject, except a wrong CRC.
ST_Can_Frame CL_Can_Scenario::malformed_frame() {
    ST_Can_Frame frame = rpm_frame();
    switch (malformed_frames_ % 4U) {
        case 0:
            frame.length = 1;
            break;
        case 1:
            frame.is_extended = true;
            break;
        case 2:
            frame.is_remote = true;
            break;
        default:
            frame = last_speed_frame_;  // Repeated counter
            break;
    }
    ++malformed_frames_;
    return frame;
}

bool CL_Can_Scenario::is_due(std::uint64_t period_ns) const {
    return ((now_ms_ * NS_PER_MS) % period_ns) == 0U;
}

}  // namespace gateway::tools
