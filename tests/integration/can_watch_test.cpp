// Runs can-sim and can-watch together, as a user would in two terminals.

#include "can_interface_test.h"
#include "hal/unique_fd.h"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <string>

#include <gtest/gtest.h>

namespace {

using gateway::hal::CL_Unique_Fd;

class CL_Can_Watch_Test : public gateway::test::CL_Can_Interface_Test {
protected:
    void TearDown() override {
        if (watcher > 0) {
            ::kill(watcher, SIGKILL);
            ::waitpid(watcher, nullptr, 0);
        }
        CL_Can_Interface_Test::TearDown();
    }

    void start_watcher() {
        std::array<int, 2> ends{};
        ASSERT_EQ(::pipe(ends.data()), 0);
        output = CL_Unique_Fd{ends[0]};
        const CL_Unique_Fd input{ends[1]};
        watcher = ::fork();
        ASSERT_GE(watcher, 0);
        if (watcher == 0) {
            ::dup2(input.get(), STDOUT_FILENO);
            ::execl(TG_CAN_WATCH_PATH, TG_CAN_WATCH_PATH, "--can", interface_name.c_str(), nullptr);
            ::_exit(127);
        }
    }

    // Returns the output up to and including the text, or all of it at the end.
    std::string read_until(const std::string& text) const {
        std::string result;
        char next = '\0';
        while ((result.find(text) == std::string::npos) && (::read(output.get(), &next, 1) == 1)) {
            result += next;
        }
        return result;
    }

    CL_Unique_Fd output;
    pid_t watcher = -1;
};

TEST_F(CL_Can_Watch_Test, ShowsDecodedAndRejectedFrames) {
    ASSERT_NO_FATAL_FAILURE(start_watcher());
    ASSERT_NE(read_until("to stop\n").find("listening"), std::string::npos);
    ASSERT_TRUE(gateway::test::run_command(std::string{TG_CAN_SIM_PATH} + " --can " + interface_name +
                                           " --scenario malformed --duration 1 --show none"));
    ASSERT_EQ(::kill(watcher, SIGTERM), 0);
    const std::string text = read_until("\x01");
    for (const auto* const expected :
         {"100#00000", "VehicleSpeed", "EngineRpm", "800.00 rpm", "BatteryTemp", "25.00 \u00B0C",
          "REJECTED: wrong length", "REJECTED: extended or remote frame",
          "REJECTED: repeated counter"}) {
        EXPECT_NE(text.find(expected), std::string::npos) << expected;
    }
    int status = -1;
    ASSERT_EQ(::waitpid(watcher, &status, 0), watcher);
    watcher = -1;
    EXPECT_EQ(status, 0);
}

}  // namespace
