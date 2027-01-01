#include "core/can_decoder.h"

#include "core/crc8.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>

namespace gateway::core {

namespace {

constexpr std::uint32_t BITS_PER_BYTE = 8U;
constexpr std::uint32_t COUNTER_VALUES = static_cast<std::uint32_t>(MAX_COUNTER) + 1U;

// Only 0x100 is protected. A second one would need its own counter state.
constexpr bool only_speed_is_protected() noexcept {
    bool result = true;
    for (const ST_Signal_Spec& spec : SIGNALS) {
        if (spec.has_protection != (spec.can_id == VEHICLE_SPEED.can_id)) {
            result = false;
        }
    }
    return result;
}
static_assert(only_speed_is_protected());

std::int64_t physical_value(const ST_Can_Frame& frame, const ST_Signal_Spec& spec) noexcept {
    std::uint32_t raw = 0U;
    for (std::uint32_t i = 0U; i < spec.raw_bytes; ++i) {
        raw |= static_cast<std::uint32_t>(frame.data[i]) << (BITS_PER_BYTE * i);
    }
    return (static_cast<std::int64_t>(raw) * spec.milli_per_bit) + spec.offset_milli;
}

std::uint8_t expected_crc(const ST_Can_Frame& frame) noexcept {
    CL_Crc8 crc{};
    for (std::size_t i = 0U; i < CRC_BYTE; ++i) {
        crc.update(frame.data[i]);
    }
    return crc.value();
}

}  // namespace

ST_Decode_Result CL_Can_Decoder::decode(const ST_Can_Frame& frame, std::uint64_t now_ns) noexcept {
    ST_Decode_Result result{};
    if (frame.is_extended || frame.is_remote) {
        result.status = E_Decode_Status::UnsupportedFrame;
        count_rejection(result.status);
        return result;
    }

    const auto* const spec =
        std::find_if(SIGNALS.cbegin(), SIGNALS.cend(),
                     [&frame](const ST_Signal_Spec& item) { return item.can_id == frame.id; });
    if (spec == SIGNALS.cend()) {
        return result;
    }

    result.status = check_frame(frame, *spec, now_ns);
    if (result.status == E_Decode_Status::Ok) {
        result.signal_id = spec->can_id;
        result.value_milli = physical_value(frame, *spec);
    } else {
        count_rejection(result.status);
    }
    return result;
}

void CL_Can_Decoder::restart_counter() noexcept {
    last_protected_.reset();
}

std::uint64_t CL_Can_Decoder::rejected_count() const noexcept {
    return std::accumulate(rejected_counts_.cbegin(), rejected_counts_.cend(), std::uint64_t{0U});
}

std::uint64_t CL_Can_Decoder::rejected_count(E_Decode_Status reason) const noexcept {
    return rejected_counts_[static_cast<std::size_t>(reason)];
}

std::uint64_t CL_Can_Decoder::lost_count() const noexcept {
    return lost_count_;
}

void CL_Can_Decoder::count_rejection(E_Decode_Status reason) noexcept {
    ++rejected_counts_[static_cast<std::size_t>(reason)];
}

E_Decode_Status CL_Can_Decoder::check_frame(const ST_Can_Frame& frame, const ST_Signal_Spec& spec,
                                            std::uint64_t now_ns) noexcept {
    E_Decode_Status status = E_Decode_Status::Ok;
    if (frame.length != spec.frame_length) {
        status = E_Decode_Status::WrongLength;
    } else if (spec.has_protection) {
        status = check_protection(frame, spec, now_ns);
    } else {
        // Nothing else to check.
    }
    return status;
}

E_Decode_Status CL_Can_Decoder::check_protection(const ST_Can_Frame& frame,
                                                 const ST_Signal_Spec& spec,
                                                 std::uint64_t now_ns) noexcept {
    if (frame.data[CRC_BYTE] != expected_crc(frame)) {
        return E_Decode_Status::BadCrc;
    }
    const std::uint8_t counter = frame.data[COUNTER_BYTE];
    if (counter > MAX_COUNTER) {
        return E_Decode_Status::BadCounter;
    }

    // After a timeout the sender may have restarted, so any counter is accepted.
    if (last_protected_.has_value() && ((now_ns - last_protected_->time_ns) <= spec.timeout_ns)) {
        const std::uint32_t step =
            ((static_cast<std::uint32_t>(counter) + COUNTER_VALUES) - last_protected_->counter) %
            COUNTER_VALUES;
        if (step == 0U) {
            return E_Decode_Status::RepeatedCounter;
        }
        lost_count_ += static_cast<std::uint64_t>(step) - 1U;
    }
    last_protected_ = ST_Last_Protected{counter, now_ns};
    return E_Decode_Status::Ok;
}

}  // namespace gateway::core
