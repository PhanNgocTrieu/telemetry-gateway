#ifndef TG_SIGNALS_H
#define TG_SIGNALS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gateway::core {

// README section 3. Values are in thousandths of the unit:
// value_milli = raw * milli_per_bit + offset_milli
struct ST_Signal_Spec {
    std::uint32_t can_id{0U};
    std::string_view name{};
    std::string_view unit{};
    std::uint8_t frame_length{0U};
    std::uint8_t raw_bytes{0U};  // Little-endian, from byte 0
    bool has_protection{false};  // Alive counter and CRC
    std::int64_t milli_per_bit{0};
    std::int64_t offset_milli{0};
    std::uint64_t period_ns{0U};
    std::uint64_t timeout_ns{0U};
};

constexpr std::uint64_t NS_PER_MS = 1'000'000U;

constexpr ST_Signal_Spec VEHICLE_SPEED{
    0x100U, "VehicleSpeed", "km/h", 4U, 2U, true, 10, 0, 20U * NS_PER_MS, 100U * NS_PER_MS};
constexpr ST_Signal_Spec ENGINE_RPM{
    0x101U, "EngineRpm", "rpm", 2U, 2U, false, 250, 0, 20U * NS_PER_MS, 100U * NS_PER_MS};
constexpr ST_Signal_Spec BATTERY_TEMP{
    0x102U, "BatteryTemp", "\u00B0C", 1U, 1U, false, 1000, -40'000, 500U * NS_PER_MS, 1500U * NS_PER_MS};

constexpr std::array<ST_Signal_Spec, 3U> SIGNALS{VEHICLE_SPEED, ENGINE_RPM, BATTERY_TEMP};

// Protection bytes of a signal with has_protection. The CRC covers all bytes before it.
constexpr std::size_t COUNTER_BYTE = 2U;
constexpr std::size_t CRC_BYTE = 3U;
constexpr std::uint8_t MAX_COUNTER = 15U;

}  // namespace gateway::core

#endif  // TG_SIGNALS_H
