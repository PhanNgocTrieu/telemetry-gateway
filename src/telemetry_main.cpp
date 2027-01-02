#include "app/telemetry_daemon.h"
#include "ipc/shm_segment.h"

#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {

using gateway::app::CL_Telemetry_Daemon;
using gateway::app::ST_Telemetry_Options;
using gateway::ipc::CL_Shm_Segment;
using gateway::ipc::E_Shm_Error;
using gateway::ipc::ST_Shm_Error;

constexpr int EXIT_RUNTIME_ERROR = 1;
constexpr int EXIT_USAGE_ERROR = 2;

constexpr std::string_view USAGE =
    "Usage: can-telemetry-daemon --can <interface> [--shm </name>] [--verbose]\n"
    "Reads CAN and publishes the samples in shared memory until Ctrl+C.\n"
    "--verbose prints the counters every second.\n";

std::optional<ST_Telemetry_Options> parse_options(const std::vector<std::string_view>& arguments) {
    ST_Telemetry_Options options{};
    std::size_t i = 0U;
    while (i < arguments.size()) {
        const std::string_view name = arguments[i];
        const bool has_value = (i + 1U) < arguments.size();
        if (name == "--verbose") {
            options.is_verbose = true;
            i += 1U;
        } else if ((name == "--can") && has_value) {
            options.interface_name = arguments[i + 1U];
            i += 2U;
        } else if ((name == "--shm") && has_value) {
            options.shm_name = arguments[i + 1U];
            i += 2U;
        } else {
            return std::nullopt;
        }
    }
    if (options.interface_name.empty()) {
        return std::nullopt;
    }
    return options;
}

int run(const ST_Telemetry_Options& options) {
    CL_Shm_Segment::Result created = CL_Shm_Segment::create(options.shm_name);
    int error = 0;
    if (const auto* const failure = std::get_if<ST_Shm_Error>(&created)) {
        if (failure->code == E_Shm_Error::AlreadyRunning) {
            std::cerr << "can-telemetry-daemon: another daemon already uses " << options.shm_name
                      << '\n';
            return EXIT_RUNTIME_ERROR;
        }
        error = failure->system_error;
    } else {
        CL_Telemetry_Daemon daemon{std::get<CL_Shm_Segment>(std::move(created)), options};
        error = daemon.run();
    }
    if (error != 0) {
        std::cerr << "can-telemetry-daemon: " << std::system_category().message(error) << '\n';
    }
    return (error == 0) ? 0 : EXIT_RUNTIME_ERROR;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> arguments{};
    for (int i = 1; i < argc; ++i) {
        arguments.emplace_back(argv[i]);
    }
    if ((arguments.size() == 1U) && (arguments.front() == "--help")) {
        std::cout << USAGE;
        return 0;
    }
    const std::optional<ST_Telemetry_Options> options = parse_options(arguments);
    if (!options.has_value()) {
        std::cerr << USAGE;
        return EXIT_USAGE_ERROR;
    }
    return run(options.value());
}
