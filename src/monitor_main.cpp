#include "app/monitor_text.h"
#include "app/telemetry_view.h"
#include "core/signals.h"
#include "hal/event_loop.h"
#include "hal/monotonic_clock.h"
#include "hal/timer.h"
#include "ipc/shm_layout.h"

#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using gateway::core::NS_PER_MS;

constexpr int EXIT_RUNTIME_ERROR = 1;
constexpr int EXIT_USAGE_ERROR = 2;

constexpr std::uint64_t UPDATE_PERIOD_NS = 100U * NS_PER_MS;

// Without a terminal, for example in a log file, print once per second.
constexpr std::uint32_t UPDATES_PER_PRINT_WITHOUT_TERMINAL = 10U;

constexpr std::string_view USAGE =
    "Usage: diag-cli-monitor [--shm </name>]\n"
    "Shows the live signals of the telemetry daemon until Ctrl+C.\n";

// Redraws the screen in place on a terminal, otherwise prints block after block.
class CL_Screen final {
public:
    explicit CL_Screen(bool is_terminal) noexcept : is_terminal_{is_terminal} {}

    void show(const std::vector<std::string>& lines) {
        std::string output{};
        if (is_terminal_ && (drawn_lines_ > 0U)) {
            output += "\x1B[" + std::to_string(drawn_lines_) + "A\r";  // Back to the first line
        }
        for (const std::string& line : lines) {
            output += line;
            output += is_terminal_ ? "\x1B[K\n" : "\n";  // Erase the rest of the old line
        }
        if (!is_terminal_) {
            output += "\n";
        }
        drawn_lines_ = lines.size();
        std::cout << output << std::flush;
    }

private:
    bool is_terminal_;
    std::size_t drawn_lines_{0U};
};

// Returns 0 or an errno value.
int run(const std::string& shm_name) {
    gateway::hal::CL_Event_Loop loop{};
    gateway::hal::CL_Timer timer{};
    if ((!loop.is_valid()) || (!timer.is_valid())) {
        return EMFILE;
    }

    const bool is_terminal = ::isatty(STDOUT_FILENO) == 1;
    const std::uint32_t updates_per_print =
        is_terminal ? 1U : UPDATES_PER_PRINT_WITHOUT_TERMINAL;
    CL_Screen screen{is_terminal};
    gateway::app::CL_Telemetry_View view{shm_name};
    std::uint32_t update_count = 0U;
    const auto refresh = [&] {
        const std::uint64_t now_ns = gateway::hal::monotonic_now_ns();
        view.update(now_ns);
        if ((update_count % updates_per_print) == 0U) {
            screen.show(gateway::app::monitor_lines(view, now_ns));
        }
        ++update_count;
    };

    int error = loop.stop_on_signals();
    if (error == 0) {
        error = loop.add(timer.fd(), [&] {
            static_cast<void>(timer.acknowledge());
            refresh();
        });
    }
    if ((error == 0) && (!timer.start_periodic(UPDATE_PERIOD_NS))) {
        error = errno;
    }
    if (error == 0) {
        refresh();
        error = loop.run();
    }
    return error;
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
    std::string shm_name{gateway::ipc::DEFAULT_SHM_NAME};
    if ((arguments.size() == 2U) && (arguments.front() == "--shm")) {
        shm_name = arguments.back();
    } else if (!arguments.empty()) {
        std::cerr << USAGE;
        return EXIT_USAGE_ERROR;
    } else {
        // Use the default name.
    }

    const int error = run(shm_name);
    if (error != 0) {
        std::cerr << "diag-cli-monitor: " << std::system_category().message(error) << '\n';
    }
    return (error == 0) ? 0 : EXIT_RUNTIME_ERROR;
}
