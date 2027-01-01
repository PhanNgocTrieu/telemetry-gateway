#ifndef TG_CAN_DECODER_H
#define TG_CAN_DECODER_H

#include "core/can_frame.h"
#include "core/signals.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace gateway::core {

enum class E_Decode_Status : std::uint8_t {
    Ok,
    UnknownId,         // Ignored, not counted as rejected
    UnsupportedFrame,  // Extended or remote
    WrongLength,
    BadCrc,
    BadCounter,      // Above 15
    RepeatedCounter  // Same as the last accepted frame. Keep this one last
};

struct ST_Decode_Result {
    E_Decode_Status status{E_Decode_Status::UnknownId};
    std::uint32_t signal_id{0U};  // This field and value_milli are set only for Ok
    std::int64_t value_milli{0};
};

// Turns CAN frames into signal values. Pure logic: the caller passes the time.
class CL_Can_Decoder final {
public:
    // now_ns must come from a monotonic clock.
    ST_Decode_Result decode(const ST_Can_Frame& frame, std::uint64_t now_ns) noexcept;

    // Call on wake-up: the next frame may have any valid counter.
    void restart_counter() noexcept;

    // All rejected frames, and those rejected for one reason.
    std::uint64_t rejected_count() const noexcept;
    std::uint64_t rejected_count(E_Decode_Status reason) const noexcept;

    // Frames skipped by the alive counter. A rejected frame is also counted
    // here once the next valid frame shows the gap.
    std::uint64_t lost_count() const noexcept;

private:
    static constexpr std::size_t STATUS_COUNT =
        static_cast<std::size_t>(E_Decode_Status::RepeatedCounter) + 1U;

    struct ST_Last_Protected {
        std::uint8_t counter{0U};
        std::uint64_t time_ns{0U};
    };

    void count_rejection(E_Decode_Status reason) noexcept;
    E_Decode_Status check_frame(const ST_Can_Frame& frame, const ST_Signal_Spec& spec,
                                std::uint64_t now_ns) noexcept;
    E_Decode_Status check_protection(const ST_Can_Frame& frame, const ST_Signal_Spec& spec,
                                     std::uint64_t now_ns) noexcept;

    std::optional<ST_Last_Protected> last_protected_{};
    std::array<std::uint64_t, STATUS_COUNT> rejected_counts_{};  // By E_Decode_Status
    std::uint64_t lost_count_{0U};
};

}  // namespace gateway::core

#endif  // TG_CAN_DECODER_H
