// Runs the real can-sim program and receives its frames with the real socket.

#include "can_interface_test.h"
#include "core/can_decoder.h"
#include "core/signals.h"
#include "hal/can_socket.h"

#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using gateway::core::E_Decode_Status;
using gateway::hal::E_Can_Event;

class CL_Can_Sim_Test : public gateway::test::CL_Can_Interface_Test {
protected:
    void TearDown() override {
        if (child > 0) {
            ::kill(child, SIGKILL);
            ::waitpid(child, nullptr, 0);
        }
        CL_Can_Interface_Test::TearDown();
    }

    void start(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), TG_CAN_SIM_PATH);
        std::vector<char*> pointers;
        for (auto& argument : arguments) {
            pointers.push_back(argument.data());
        }
        pointers.push_back(nullptr);
        child = ::fork();
        ASSERT_GE(child, 0);
        if (child == 0) {
            ::execv(pointers.front(), pointers.data());
            ::_exit(127);
        }
    }

    int exit_code() {
        int status = -1;
        EXPECT_EQ(::waitpid(child, &status, 0), child);
        child = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    pid_t child = -1;
};

TEST_F(CL_Can_Sim_Test, NormalTrafficIsDecodedWithoutErrors) {
    gateway::hal::CL_Can_Socket socket;
    ASSERT_EQ(socket.open(interface_name), 0);
    start({"--can", interface_name, "--scenario", "normal", "--duration", "2"});

    gateway::core::CL_Can_Decoder decoder;
    std::map<std::uint32_t, std::uint64_t> counts;
    pollfd item{socket.fd(), POLLIN, 0};
    while (::poll(&item, 1, 1000) == 1) {  // Ends one second after the last frame
        const auto event = socket.read();
        ASSERT_EQ(event.type, E_Can_Event::Frame);
        const auto result = decoder.decode(event.frame, event.timestamp_ns);
        EXPECT_EQ(result.status, E_Decode_Status::Ok);
        ++counts[result.signal_id];
    }
    EXPECT_EQ(exit_code(), 0);
    EXPECT_EQ(counts[0x100], 100U);
    EXPECT_EQ(counts[0x101], 100U);
    EXPECT_EQ(counts[0x102], 4U);
    EXPECT_EQ(decoder.lost_count(), 0U);
    EXPECT_EQ(socket.dropped_count(), 0U);
}

TEST_F(CL_Can_Sim_Test, StopsCleanlyOnSigterm) {
    gateway::hal::CL_Can_Socket socket;
    ASSERT_EQ(socket.open(interface_name), 0);
    start({"--can", interface_name, "--scenario", "normal"});
    pollfd item{socket.fd(), POLLIN, 0};
    ASSERT_EQ(::poll(&item, 1, 5000), 1);  // It is running
    ASSERT_EQ(::kill(child, SIGTERM), 0);
    EXPECT_EQ(exit_code(), 0);
}

TEST_F(CL_Can_Sim_Test, ReportsAMissingInterface) {
    start({"--can", "tg_missing", "--scenario", "normal"});
    EXPECT_EQ(exit_code(), 1);
}

TEST_F(CL_Can_Sim_Test, RejectsWrongArguments) {
    const std::vector<std::vector<std::string>> wrong = {
        {},
        {"--can"},
        {"--can", interface_name},
        {"--scenario", "normal"},
        {"--can", interface_name, "--scenario", "unknown"},
        {"--can", interface_name, "--scenario", "normal", "--duration", "0"},
        {"--can", interface_name, "--scenario", "normal", "--duration", "5x"},
        {"--can", interface_name, "--scenario", "normal", "--other", "1"}};
    for (const auto& arguments : wrong) {
        start(arguments);
        EXPECT_EQ(exit_code(), 2);
    }
}

}  // namespace
