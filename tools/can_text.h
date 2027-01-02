#ifndef TG_CAN_TEXT_H
#define TG_CAN_TEXT_H

#include "core/can_decoder.h"
#include "core/can_frame.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace gateway::tools {

// The notation of can-utils, for example "100#10270065".
std::string to_text(const core::ST_Can_Frame& frame);

// Two decimals, which is exact for every signal: 100000 gives "100.00".
std::string value_to_text(std::int64_t value_milli);

std::string_view to_text(core::E_Decode_Status status);

// Seconds since the start, for example "   1.020 s".
std::string time_to_text(std::uint64_t time_ms);

enum class E_Show : std::uint8_t { None, Some, All };

// "none", "some" or "all".
std::optional<E_Show> parse_show(std::string_view name);

// Keeps the output readable: with Some, it shows each kind of frame about
// twice per second.
class CL_Frame_Display final {
public:
    explicit CL_Frame_Display(E_Show show);
    bool should_show(const core::ST_Can_Frame& frame, std::uint64_t now_ms);

private:
    E_Show show_;
    std::map<std::uint64_t, std::uint64_t> last_shown_ms_{};  // By kind of frame
};

}  // namespace gateway::tools

#endif  // TG_CAN_TEXT_H
