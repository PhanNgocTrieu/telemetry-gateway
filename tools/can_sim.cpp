// Sends simulated vehicle traffic to a CAN interface.

#include "can_sim_scenario.h"
#include "can_text.h"
#include "core/signals.h"
#include "hal/event_loop.h"
#include "hal/timer.h"
#include "hal/unique_fd.h"

#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace {

using gateway::core::ST_Can_Frame;
using gateway::hal::CL_Unique_Fd;

constexpr int EXIT_RUNTIME_ERROR = 1;
constexpr int EXIT_USAGE_ERROR = 2;

// If the process was stopped for longer, skip that time: a real sensor does
// not send its old frames later.
constexpr std::uint64_t MAX_CATCH_UP_MS = 20;

constexpr std::string_view USAGE =
    "Usage: can-sim --can <interface> --scenario <name> [--duration <seconds>]\n"
    "               [--show none|some|all]\n"
    "Scenarios: normal, overheat, silence, malformed, bad-crc, burst\n"
    "Runs until Ctrl+C if no duration is given. The default, --show some, limits\n"
    "the output to about two lines per second for each kind of frame.\n";

struct ST_Options {
    std::string interface_name;
    gateway::tools::E_Scenario scenario = gateway::tools::E_Scenario::Normal;
    std::uint64_t duration_ms = std::numeric_limits<std::uint64_t>::max();
    gateway::tools::E_Show show = gateway::tools::E_Show::Some;
};

std::optional<std::uint64_t> parse_duration_ms(std::string_view text) {
    std::uint32_t seconds = 0;
    const char* const end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, seconds);
    if ((result.ec != std::errc{}) || (result.ptr != end) || (seconds == 0U)) {
        return std::nullopt;
    }
    return std::uint64_t{seconds} * 1000U;
}

std::optional<ST_Options> parse_options(int count, const char* const* arguments) {
    ST_Options options;
    bool has_scenario = false;
    for (int i = 1; i < count; i += 2) {
        if ((i + 1) >= count) {
            return std::nullopt;
        }
        const std::string_view name = arguments[i];
        const std::string_view value = arguments[i + 1];
        if (name == "--can") {
            options.interface_name = value;
        } else if (name == "--scenario") {
            const auto scenario = gateway::tools::parse_scenario(value);
            if (!scenario.has_value()) {
                return std::nullopt;
            }
            options.scenario = *scenario;
            has_scenario = true;
        } else if (name == "--duration") {
            const auto duration_ms = parse_duration_ms(value);
            if (!duration_ms.has_value()) {
                return std::nullopt;
            }
            options.duration_ms = *duration_ms;
        } else if (name == "--show") {
            const auto show = gateway::tools::parse_show(value);
            if (!show.has_value()) {
                return std::nullopt;
            }
            options.show = *show;
        } else {
            return std::nullopt;
        }
    }
    if (options.interface_name.empty() || !has_scenario) {
        return std::nullopt;
    }
    return options;
}

// Returns an invalid descriptor and sets errno on failure.
CL_Unique_Fd open_sender(const std::string& interface_name) {
    const unsigned int index = ::if_nametoindex(interface_name.c_str());
    if (index == 0U) {
        return CL_Unique_Fd{};
    }
    CL_Unique_Fd fd{::socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW)};
    sockaddr_can address{};
    address.can_family = AF_CAN;
    address.can_ifindex = static_cast<int>(index);
    // An empty filter: this socket never reads.
    if (!fd.is_valid() || (::setsockopt(fd.get(), SOL_CAN_RAW, CAN_RAW_FILTER, nullptr, 0) != 0) ||
        (::bind(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)) {
        const int error = errno;
        fd.reset();
        errno = error;
    }
    return fd;
}

// Returns 0 or an errno value.
int send_frame(int fd, const ST_Can_Frame& frame) {
    can_frame raw{};
    raw.can_id = frame.id | (frame.is_extended ? CAN_EFF_FLAG : 0U) |
                 (frame.is_remote ? CAN_RTR_FLAG : 0U);
    raw.len = frame.length;
    std::copy(frame.data.begin(), frame.data.end(), std::begin(raw.data));
    return (::write(fd, &raw, sizeof(raw)) == static_cast<ssize_t>(sizeof(raw))) ? 0 : errno;
}

int fail(const std::string& action, int error) {
    std::cerr << "can-sim: " << action << ": " << std::strerror(error) << '\n';
    return EXIT_RUNTIME_ERROR;
}

int run(const ST_Options& options) {
    const CL_Unique_Fd sender = open_sender(options.interface_name);
    if (!sender.is_valid()) {
        return fail("cannot open " + options.interface_name, errno);
    }

    gateway::hal::CL_Event_Loop loop;
    gateway::hal::CL_Timer timer;
    if (!loop.is_valid() || !timer.is_valid()) {
        return fail("cannot create the event loop", errno);
    }

    gateway::tools::CL_Can_Scenario scenario{options.scenario};
    gateway::tools::CL_Frame_Display display{options.show};
    std::uint64_t elapsed_ms = 0;
    std::uint64_t sent = 0;
    std::uint64_t not_sent = 0;
    int send_error = 0;
    const auto send_next_ms = [&] {
        for (const ST_Can_Frame& frame : scenario.next_ms()) {
            const int error = send_frame(sender.get(), frame);
            if (error == 0) {
                ++sent;
                if (display.should_show(frame, elapsed_ms)) {
                    std::cout << "TX " << gateway::tools::time_to_text(elapsed_ms) << "  "
                              << gateway::tools::to_text(frame) << std::endl;
                }
            } else if ((error == ENOBUFS) || (error == EAGAIN)) {
                ++not_sent;  // The bus is too busy, or nobody acknowledges
            } else {
                send_error = error;
                loop.stop();
                return;
            }
        }
        ++elapsed_ms;
        if (elapsed_ms >= options.duration_ms) {
            loop.stop();
        }
    };
    const auto on_timer = [&] {
        const std::uint64_t steps = std::min(timer.acknowledge(), MAX_CATCH_UP_MS);
        for (std::uint64_t i = 0;
             (i < steps) && (send_error == 0) && (elapsed_ms < options.duration_ms); ++i) {
            send_next_ms();
        }
    };

    int error = loop.stop_on_signals();
    if (error == 0) {
        error = loop.add(timer.fd(), on_timer);
    }
    if ((error == 0) && !timer.start_periodic(gateway::core::NS_PER_MS)) {
        error = errno;
    }
    if (error == 0) {
        error = loop.run();
    }
    if (error != 0) {
        return fail("event loop", error);
    }
    std::cout << "can-sim: sent " << sent << " frames, " << not_sent << " not sent\n";
    return (send_error == 0) ? 0 : fail("cannot send on " + options.interface_name, send_error);
}

}  // namespace

int main(int argc, char** argv) {
    if ((argc == 2) && (std::string_view{argv[1]} == "--help")) {
        std::cout << USAGE;
        return 0;
    }
    const auto options = parse_options(argc, argv);
    if (!options.has_value()) {
        std::cerr << USAGE;
        return EXIT_USAGE_ERROR;
    }
    return run(*options);
}
