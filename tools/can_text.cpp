#include "can_text.h"

#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <ios>
#include <sstream>

namespace gateway::tools {

namespace {

// A little under 500 ms, so that the 500 ms temperature signal is never skipped.
constexpr std::uint64_t SHOW_PERIOD_MS = 450;

}  // namespace

std::string to_text(const core::ST_Can_Frame& frame) {
    std::ostringstream text;
    text << std::hex << std::uppercase << std::setfill('0') << std::setw(frame.is_extended ? 8 : 3)
         << frame.id << '#';
    if (frame.is_remote) {
        text << 'R';
    } else {
        const std::size_t length = std::min<std::size_t>(frame.length, frame.data.size());
        for (std::size_t i = 0; i < length; ++i) {
            text << std::setw(2) << static_cast<unsigned>(frame.data[i]);
        }
    }
    return text.str();
}

std::string value_to_text(std::int64_t value_milli) {
    const bool is_negative = value_milli < 0;
    const std::int64_t magnitude = is_negative ? -value_milli : value_milli;
    std::ostringstream text;
    text << (is_negative ? "-" : "") << (magnitude / 1000) << '.' << std::setfill('0')
         << std::setw(2) << ((magnitude % 1000) / 10);
    return text.str();
}

std::string_view to_text(core::E_Decode_Status status) {
    switch (status) {
        case core::E_Decode_Status::Ok:
            return "ok";
        case core::E_Decode_Status::UnknownId:
            return "unknown ID";
        case core::E_Decode_Status::UnsupportedFrame:
            return "extended or remote frame";
        case core::E_Decode_Status::WrongLength:
            return "wrong length";
        case core::E_Decode_Status::BadCrc:
            return "wrong CRC";
        case core::E_Decode_Status::BadCounter:
            return "counter above 15";
        case core::E_Decode_Status::RepeatedCounter:
            return "repeated counter";
    }
    return "?";
}

std::string time_to_text(std::uint64_t time_ms) {
    std::ostringstream text;
    text << std::setw(6) << (time_ms / 1000U) << '.' << std::setfill('0') << std::setw(3)
         << (time_ms % 1000U) << " s";
    return text.str();
}

std::optional<E_Show> parse_show(std::string_view name) {
    std::optional<E_Show> show;
    if (name == "none") {
        show = E_Show::None;
    } else if (name == "some") {
        show = E_Show::Some;
    } else if (name == "all") {
        show = E_Show::All;
    }
    return show;
}

CL_Frame_Display::CL_Frame_Display(E_Show show) : show_{show} {}

bool CL_Frame_Display::should_show(const core::ST_Can_Frame& frame, std::uint64_t now_ms) {
    if (show_ != E_Show::Some) {
        return show_ == E_Show::All;
    }
    const std::uint64_t kind = (std::uint64_t{frame.id} << 10U) |
                               (std::uint64_t{frame.is_extended} << 9U) |
                               (std::uint64_t{frame.is_remote} << 8U) | frame.length;
    const auto [last, is_new] = last_shown_ms_.try_emplace(kind, now_ms);
    const bool show = is_new || ((now_ms - last->second) >= SHOW_PERIOD_MS);
    if (show) {
        last->second = now_ms;
    }
    return show;
}

}  // namespace gateway::tools
