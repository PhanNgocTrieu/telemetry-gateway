#include "app/monitor_text.h"

#include "core/signals.h"
#include "core/value_text.h"
#include "ipc/shm_layout.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace gateway::app {

namespace {

constexpr std::size_t NAME_WIDTH = 15U;
constexpr std::size_t VALUE_WIDTH = 10U;
constexpr std::size_t UNIT_WIDTH = 7U;

// Counts characters, not bytes: the degree sign takes two bytes in UTF-8.
std::size_t visible_width(const std::string& text) {
    constexpr std::uint32_t CONTINUATION_MASK = 0xC0U;
    constexpr std::uint32_t CONTINUATION = 0x80U;
    std::size_t width = 0U;
    for (const char item : text) {
        const std::uint32_t byte = static_cast<std::uint8_t>(item);
        if ((byte & CONTINUATION_MASK) != CONTINUATION) {
            ++width;
        }
    }
    return width;
}

std::string padding(const std::string& text, std::size_t width) {
    const std::size_t used = visible_width(text);
    return std::string((used < width) ? (width - used) : 0U, ' ');
}

std::string seconds(std::uint64_t duration_ns) {
    constexpr std::uint64_t MS_PER_TENTH = 100U;
    const std::uint64_t tenths = duration_ns / (MS_PER_TENTH * core::NS_PER_MS);
    return std::to_string(tenths / 10U) + "." + std::to_string(tenths % 10U) + " s";
}

std::string waiting_reason(const std::optional<ipc::ST_Shm_Error>& error) {
    std::string reason = "WAITING for the telemetry daemon";
    if (error.has_value()) {
        switch (error->code) {
            case ipc::E_Shm_Error::VersionMismatch:
                reason = "WAITING: the daemon uses layout version " +
                         std::to_string(error->found_version) + ", this program needs " +
                         std::to_string(ipc::SHM_VERSION);
                break;
            case ipc::E_Shm_Error::BadMagic:
            case ipc::E_Shm_Error::SizeMismatch:
                reason = "WAITING: the shared memory is not from a matching daemon";
                break;
            case ipc::E_Shm_Error::SystemError:
                reason = "WAITING: " + std::system_category().message(error->system_error);
                break;
            case ipc::E_Shm_Error::AlreadyRunning:
            case ipc::E_Shm_Error::NotFound:
            case ipc::E_Shm_Error::NotReady:
                break;
        }
    }
    return reason;
}

std::string state_line(const CL_Telemetry_View& view) {
    std::string text{};
    switch (view.state()) {
        case E_Link_State::Waiting:
            text = waiting_reason(view.last_error());
            break;
        case E_Link_State::Live:
            text = "LIVE";
            break;
        case E_Link_State::Stale:
            text = "STALE: no heartbeat for " + seconds(view.heartbeat_age_ns());
            break;
    }
    return "Telemetry daemon: " + text;
}

std::string signal_line(const core::ST_Signal_Spec& spec,
                        const std::optional<ipc::ST_Sample>& sample, std::uint64_t now_ns) {
    const std::string name{spec.name};
    std::string line = name + padding(name, NAME_WIDTH);
    if (sample.has_value()) {
        const std::string value = core::value_to_text(sample->value_milli);
        const std::string unit{spec.unit};
        const std::uint64_t age_ns =
            (now_ns > sample->timestamp_ns) ? (now_ns - sample->timestamp_ns) : 0U;
        line += padding(value, VALUE_WIDTH) + value + " " + unit + padding(unit, UNIT_WIDTH) +
                seconds(age_ns) + " ago";
        if (age_ns > spec.timeout_ns) {
            line += "  OLD";
        }
    } else {
        line += padding("-", VALUE_WIDTH) + "-";
    }
    return line;
}

}  // namespace

std::vector<std::string> monitor_lines(const CL_Telemetry_View& view, std::uint64_t now_ns) {
    std::vector<std::string> lines{state_line(view), ""};
    for (std::size_t i = 0U; i < core::SIGNALS.size(); ++i) {
        lines.push_back(signal_line(core::SIGNALS[i], view.latest(i), now_ns));
    }
    lines.emplace_back("");
    lines.push_back("Samples:    received " + std::to_string(view.received_count()) + ", missed " +
                    std::to_string(view.missed_count()));
    lines.push_back("CAN frames: rejected " + std::to_string(view.rejected_count()) + ", lost " +
                    std::to_string(view.lost_count()) + ", dropped " +
                    std::to_string(view.dropped_count()));
    return lines;
}

}  // namespace gateway::app
