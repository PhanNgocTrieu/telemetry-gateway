// Needs a CAN interface. As root, each test creates and deletes its own.
// Otherwise vcan0 is used, and tests that change an interface are skipped.
// With TG_REQUIRE_ALL_TESTS set, as in CI, a skip is a failure.

#include "hal/can_socket.h"

#include "core/can_decoder.h"
#include "core/signals.h"
#include "hal/monotonic_clock.h"
#include "hal/unique_fd.h"

#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <string>

#include <gtest/gtest.h>

namespace {

using gateway::core::CL_Can_Decoder;
using gateway::core::E_Decode_Status;
using gateway::hal::CL_Can_Socket;
using gateway::hal::CL_Unique_Fd;
using gateway::hal::E_Can_Event;
using gateway::hal::monotonic_now_ns;
using gateway::hal::ST_Can_Event;

const std::string OWN_INTERFACE = "tgtest0";

bool run_command(const std::string& command) {
    return std::system(command.c_str()) == 0;
}

class CL_Can_Socket_Test : public ::testing::Test {
protected:
    void SetUp() override {
        if (is_root()) {
            interface_name = OWN_INTERFACE;
            ASSERT_TRUE(run_command("ip link add " + interface_name + " type vcan"));
            ASSERT_TRUE(run_command("ip link set " + interface_name + " up"));
        } else if (::if_nametoindex(interface_name.c_str()) == 0U) {
            skip("no vcan0; see README section 12");
            return;
        }
        open_sender();
    }

    void TearDown() override {
        if (is_root() && (::if_nametoindex(OWN_INTERFACE.c_str()) != 0U)) {
            EXPECT_TRUE(run_command("ip link delete " + OWN_INTERFACE));
        }
    }

    static bool is_root() { return ::geteuid() == 0U; }

    static void skip(const std::string& reason) {
        if (std::getenv("TG_REQUIRE_ALL_TESTS") != nullptr) {
            FAIL() << reason;
        }
        GTEST_SKIP() << reason;
    }

    void open_sender() {
        sender = CL_Unique_Fd{::socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW)};
        ASSERT_TRUE(sender.is_valid());
        ASSERT_EQ(::setsockopt(sender.get(), SOL_CAN_RAW, CAN_RAW_FILTER, nullptr, 0), 0);
        sockaddr_can address{};
        address.can_family = AF_CAN;
        address.can_ifindex = static_cast<int>(::if_nametoindex(interface_name.c_str()));
        ASSERT_EQ(::bind(sender.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)), 0);
    }

    void send(std::uint32_t id, std::initializer_list<std::uint8_t> bytes) const {
        can_frame frame{};
        frame.can_id = id;
        frame.len = static_cast<std::uint8_t>(bytes.size());
        std::copy(bytes.begin(), bytes.end(), std::begin(frame.data));
        ASSERT_EQ(::write(sender.get(), &frame, sizeof(frame)), static_cast<ssize_t>(sizeof(frame)));
    }

    // Waits for up to one second, as the event loop would.
    ST_Can_Event next_event() {
        pollfd item{socket.fd(), POLLIN, 0};
        EXPECT_EQ(::poll(&item, 1, 1000), 1);
        return socket.read();
    }

    std::string interface_name = "vcan0";
    CL_Unique_Fd sender;
    CL_Can_Socket socket;
};

TEST_F(CL_Can_Socket_Test, ReceivesAFrameWithATimestamp) {
    ASSERT_EQ(socket.open(interface_name), 0);
    EXPECT_EQ(socket.read().type, E_Can_Event::Nothing);
    const std::uint64_t before = monotonic_now_ns();
    send(0x101, {0xE0, 0x2E});
    const auto event = next_event();
    ASSERT_EQ(event.type, E_Can_Event::Frame);
    EXPECT_EQ(event.frame.id, 0x101U);
    EXPECT_EQ(event.frame.length, 2U);
    EXPECT_EQ(event.frame.data[0], 0xE0U);
    EXPECT_EQ(event.frame.data[1], 0x2EU);
    EXPECT_FALSE(event.frame.is_extended);
    EXPECT_FALSE(event.frame.is_remote);
    EXPECT_GE(event.timestamp_ns, before);
    EXPECT_LE(event.timestamp_ns, monotonic_now_ns());

    CL_Can_Decoder decoder;
    EXPECT_EQ(decoder.decode(event.frame, event.timestamp_ns).value_milli, 3'000'000);
}

TEST_F(CL_Can_Socket_Test, KernelFiltersUnknownIds) {
    ASSERT_EQ(socket.open(interface_name), 0);
    send(0x0FF, {1});
    send(0x103, {1});
    send(0x102, {0x41});
    EXPECT_EQ(next_event().frame.id, 0x102U);
    EXPECT_EQ(socket.read().type, E_Can_Event::Nothing);
}

TEST_F(CL_Can_Socket_Test, ExtendedAndRemoteFramesReachTheDecoder) {
    ASSERT_EQ(socket.open(interface_name), 0);
    CL_Can_Decoder decoder;
    send(0x1F102U | CAN_EFF_FLAG, {0x41});
    const auto extended = next_event();
    EXPECT_TRUE(extended.frame.is_extended);
    EXPECT_EQ(extended.frame.id, 0x1F102U);
    EXPECT_EQ(decoder.decode(extended.frame, 0).status, E_Decode_Status::UnsupportedFrame);
    send(0x102U | CAN_RTR_FLAG, {});
    const auto remote = next_event();
    EXPECT_TRUE(remote.frame.is_remote);
    EXPECT_EQ(decoder.decode(remote.frame, 0).status, E_Decode_Status::UnsupportedFrame);
}

// vcan never creates error frames, but it forwards the ones we send.
TEST_F(CL_Can_Socket_Test, ReportsBusEvents) {
    ASSERT_EQ(socket.open(interface_name), 0);
    send(CAN_ERR_FLAG | CAN_ERR_BUSOFF, {0, 0, 0, 0, 0, 0, 0, 0});
    EXPECT_EQ(next_event().type, E_Can_Event::BusOff);
    send(CAN_ERR_FLAG | CAN_ERR_RESTARTED, {0, 0, 0, 0, 0, 0, 0, 0});
    EXPECT_EQ(next_event().type, E_Can_Event::Restarted);
    send(CAN_ERR_FLAG | CAN_ERR_CRTL, {0, CAN_ERR_CRTL_RX_PASSIVE, 0, 0, 0, 0, 0, 0});
    const auto problem = next_event();
    EXPECT_EQ(problem.type, E_Can_Event::ControllerProblem);
    EXPECT_EQ(problem.controller_status, CAN_ERR_CRTL_RX_PASSIVE);
}

TEST_F(CL_Can_Socket_Test, CountsEveryFrameTheKernelDrops) {
    constexpr std::uint64_t SENT = 5000;
    std::uint64_t total = 0;
    for (int round = 1; round <= 2; ++round) {
        ASSERT_EQ(socket.open(interface_name), 0);  // The total continues after a reopen
        for (std::uint64_t i = 0; i < SENT; ++i) {
            send(0x102, {0x41});
        }
        while (socket.read().type == E_Can_Event::Frame) {
            ++total;
        }
        send(0x102, {0x41});  // Carries the final drop counter
        EXPECT_EQ(next_event().type, E_Can_Event::Frame);
        ++total;
        EXPECT_EQ(total + socket.dropped_count(), static_cast<std::uint64_t>(round) * (SENT + 1U));
    }
    EXPECT_GT(socket.dropped_count(), 0U);
}

TEST_F(CL_Can_Socket_Test, ReportsAMissingInterface) {
    EXPECT_EQ(socket.open("tg_missing"), ENODEV);
    EXPECT_EQ(socket.fd(), -1);
    EXPECT_EQ(socket.read().type, E_Can_Event::Failed);
}

TEST_F(CL_Can_Socket_Test, ReportsAnInterfaceThatGoesDownAndReopens) {
    if (!is_root()) {
        skip("needs root");
        return;
    }
    ASSERT_EQ(socket.open(interface_name), 0);
    ASSERT_TRUE(run_command("ip link set " + interface_name + " down"));
    const auto event = next_event();
    EXPECT_EQ(event.type, E_Can_Event::Failed);
    EXPECT_EQ(event.system_error, ENETDOWN);
    EXPECT_EQ(socket.open(interface_name), ENETDOWN);

    ASSERT_TRUE(run_command("ip link set " + interface_name + " up"));
    ASSERT_EQ(socket.open(interface_name), 0);
    open_sender();
    send(0x102, {0x41});
    EXPECT_EQ(next_event().type, E_Can_Event::Frame);
}

TEST_F(CL_Can_Socket_Test, ReportsADeletedInterface) {
    if (!is_root()) {
        skip("needs root");
        return;
    }
    ASSERT_EQ(socket.open(interface_name), 0);
    ASSERT_TRUE(run_command("ip link delete " + interface_name));
    EXPECT_EQ(next_event().type, E_Can_Event::Failed);
    EXPECT_EQ(socket.open(interface_name), ENODEV);
}

}  // namespace
