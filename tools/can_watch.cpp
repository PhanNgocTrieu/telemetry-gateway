// Shows the CAN frames that the gateway receives and what the decoder makes of
// them. It uses the same socket and decoder as the telemetry daemon.

#include "can_text.h"
#include "core/can_decoder.h"
#include "core/signals.h"
#include "core/value_text.h"
#include "hal/can_socket.h"
#include "hal/event_loop.h"
#include "hal/monotonic_clock.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {

using gateway::core::E_Decode_Status;
using gateway::hal::E_Can_Event;
using gateway::hal::ST_Can_Event;
using gateway::tools::E_Show;

constexpr int EXIT_RUNTIME_ERROR = 1;
constexpr int EXIT_USAGE_ERROR = 2;

constexpr std::string_view USAGE =
    "Usage: can-watch --can <interface> [--show none|some|all]\n"
    "Shows received frames until Ctrl+C. Rejected frames are always shown,\n"
    "except with none. The default, some, limits good frames to about two\n"
    "lines per second for each signal.\n";

struct ST_Options {
    std::string interface_name;
    E_Show show = E_Show::Some;
};

std::optional<ST_Options> parse_options(int count, const char* const* arguments) {
    ST_Options options;
    if ((count % 2) == 0) {
        return std::nullopt;
    }
    for (int i = 1; i < count; i += 2) {
        const std::string_view name = arguments[i];
        const std::string_view value = arguments[i + 1];
        const auto show = gateway::tools::parse_show(value);
        if (name == "--can") {
            options.interface_name = value;
        } else if ((name == "--show") && show.has_value()) {
            options.show = *show;
        } else {
            return std::nullopt;
        }
    }
    if (options.interface_name.empty()) {
        return std::nullopt;
    }
    return options;
}

int fail(const std::string& action, int error) {
    std::cerr << "can-watch: " << action << ": " << std::strerror(error) << '\n';
    return EXIT_RUNTIME_ERROR;
}

class CL_Watcher final {
public:
    explicit CL_Watcher(E_Show show) : show_{show}, display_{show} {}

    void handle(const ST_Can_Event& event) {
        const std::uint64_t now_ms =
            (event.timestamp_ns - start_ns_) / gateway::core::NS_PER_MS;
        switch (event.type) {
            case E_Can_Event::Frame:
                handle_frame(event, now_ms);
                break;
            case E_Can_Event::BusOff:
                show_bus_event(now_ms, "bus-off");
                break;
            case E_Can_Event::Restarted:
                show_bus_event(now_ms, "controller restarted");
                break;
            case E_Can_Event::ControllerProblem:
                show_bus_event(now_ms, "controller problem");
                break;
            case E_Can_Event::Nothing:
            case E_Can_Event::Failed:
                break;
        }
    }

    void show_summary(std::uint64_t dropped) const {
        std::cout << "can-watch: " << accepted_ << " accepted, " << decoder_.rejected_count()
                  << " rejected, " << decoder_.lost_count() << " lost, " << dropped
                  << " dropped by the kernel\n";
    }

private:
    void handle_frame(const ST_Can_Event& event, std::uint64_t now_ms) {
        const auto result = decoder_.decode(event.frame, event.timestamp_ns);
        const bool is_ok = result.status == E_Decode_Status::Ok;
        accepted_ += is_ok ? 1U : 0U;
        const bool show = is_ok ? display_.should_show(event.frame, now_ms) : (show_ != E_Show::None);
        if (!show) {
            return;
        }
        std::cout << "RX " << gateway::tools::time_to_text(now_ms) << "  " << std::left
                  << std::setw(14) << gateway::tools::to_text(event.frame);
        if (is_ok) {
            const auto& signals = gateway::core::SIGNALS;
            const auto* const spec =
                std::find_if(signals.begin(), signals.end(), [&result](const auto& item) {
                    return item.can_id == result.signal_id;
                });
            std::cout << std::setw(13) << spec->name << std::right << std::setw(9)
                      << gateway::core::value_to_text(result.value_milli) << ' ' << spec->unit;
        } else {
            std::cout << std::right << "REJECTED: " << gateway::tools::to_text(result.status);
        }
        std::cout << std::endl;
    }

    void show_bus_event(std::uint64_t now_ms, std::string_view text) const {
        if (show_ != E_Show::None) {
            std::cout << "RX " << gateway::tools::time_to_text(now_ms) << "  BUS: " << text
                      << std::endl;
        }
    }

    E_Show show_;
    gateway::tools::CL_Frame_Display display_;
    gateway::core::CL_Can_Decoder decoder_{};
    std::uint64_t start_ns_ = gateway::hal::monotonic_now_ns();
    std::uint64_t accepted_ = 0;
};

int run(const ST_Options& options) {
    gateway::hal::CL_Event_Loop loop;
    if (!loop.is_valid()) {
        return fail("cannot create the event loop", errno);
    }
    gateway::hal::CL_Can_Socket socket;
    const int open_error = socket.open(options.interface_name);
    if (open_error != 0) {
        return fail("cannot open " + options.interface_name, open_error);
    }

    CL_Watcher watcher{options.show};
    int read_error = 0;
    int error = loop.stop_on_signals();
    if (error == 0) {
        error = loop.add(socket.fd(), [&] {
            const ST_Can_Event event = socket.read();
            if (event.type == E_Can_Event::Failed) {
                read_error = event.system_error;
                loop.stop();
            } else {
                watcher.handle(event);
            }
        });
    }
    if (error == 0) {
        std::cout << "can-watch: listening on " << options.interface_name << ", Ctrl+C to stop"
                  << std::endl;
        error = loop.run();
    }
    if (error != 0) {
        return fail("event loop", error);
    }
    watcher.show_summary(socket.dropped_count());
    return (read_error == 0) ? 0 : fail("cannot read " + options.interface_name, read_error);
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
