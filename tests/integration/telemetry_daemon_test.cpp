// Runs the real daemon and reads its shared memory as a CLI would.

#include "can_interface_test.h"
#include "child_process.h"
#include "hal/monotonic_clock.h"
#include "ipc/broadcast_ring_reader.h"
#include "ipc/shm_segment.h"

#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

namespace {

using gateway::ipc::CL_Broadcast_Ring_Reader;
using gateway::ipc::CL_Shm_Segment;
using gateway::ipc::E_Shm_Error;
using gateway::ipc::ST_Shm_Error;
using gateway::test::CL_Child_Process;
using gateway::test::run_command;

bool wait_until(const std::function<bool()>& condition) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return true;
}

class CL_Telemetry_Daemon_Test : public gateway::test::CL_Can_Interface_Test {
protected:
    void TearDown() override {
        daemon.reset();
        ::shm_unlink(shm_name.c_str());
        ::shm_unlink((shm_name + ".lock").c_str());
        CL_Can_Interface_Test::TearDown();
    }

    std::vector<std::string> command(const std::string& interface) const {
        return {TG_TELEMETRY_DAEMON_PATH, "--can", interface, "--shm", shm_name};
    }

    void start_daemon(const std::string& interface) {
        daemon = std::make_unique<CL_Child_Process>(command(interface));
    }

    // Waits for a segment whose generation differs from the given one.
    std::unique_ptr<CL_Shm_Segment> open_segment(std::uint64_t old_generation = 0) const {
        std::unique_ptr<CL_Shm_Segment> segment;
        EXPECT_TRUE(wait_until([&] {
            auto result = CL_Shm_Segment::open(shm_name);
            if (auto* const opened = std::get_if<CL_Shm_Segment>(&result)) {
                if (opened->layout()->header.generation.load() != old_generation) {
                    segment = std::make_unique<CL_Shm_Segment>(std::move(*opened));
                }
            }
            return segment != nullptr;
        }));
        return segment;
    }

    int run_can_sim(const std::string& scenario, int seconds) const {
        CL_Child_Process sim{{TG_CAN_SIM_PATH, "--can", interface_name, "--scenario", scenario,
                              "--duration", std::to_string(seconds), "--show", "none"}};
        return sim.wait();
    }

    // Sends traffic until the daemon publishes: it may still be connecting.
    bool data_flows(const CL_Shm_Segment& segment) const {
        const auto& index = segment.layout()->header.write_index;
        const std::uint64_t before = index.load();
        for (int attempt = 0; (attempt < 5) && (index.load() == before); ++attempt) {
            if (run_can_sim("normal", 1) != 0) {
                return false;
            }
        }
        return index.load() > before;
    }

    std::string shm_name = "/tg_daemon_test_" + std::to_string(::getpid());
    std::unique_ptr<CL_Child_Process> daemon;
};

TEST_F(CL_Telemetry_Daemon_Test, PublishesEveryGoodSample) {
    start_daemon(interface_name);
    const auto segment = open_segment();
    ASSERT_NE(segment, nullptr);
    ASSERT_TRUE(data_flows(*segment));  // It has connected

    CL_Broadcast_Ring_Reader first{*segment->layout()};
    CL_Broadcast_Ring_Reader second{*segment->layout()};
    const std::uint64_t start_ns = gateway::hal::monotonic_now_ns();
    ASSERT_EQ(run_can_sim("bad-crc", 2), 0);
    for (auto* const reader : {&first, &second}) {
        std::map<std::uint32_t, int> counts;
        std::uint64_t last_ns = start_ns;
        EXPECT_TRUE(wait_until([&] {
            while (const auto sample = reader->read_next()) {
                EXPECT_GE(sample->timestamp_ns, last_ns);
                last_ns = sample->timestamp_ns;
                ++counts[sample->signal_id];
            }
            return counts[0x101] >= 100;
        }));
        EXPECT_EQ(counts[0x100], 80);
        EXPECT_EQ(counts[0x101], 100);
        EXPECT_EQ(counts[0x102], 4);
        EXPECT_EQ(reader->missed_count(), 0U);
    }
    EXPECT_TRUE(wait_until([&] { return segment->layout()->header.rejected_count.load() == 20U; }));
    EXPECT_EQ(segment->layout()->header.dropped_count.load(), 0U);
}

TEST_F(CL_Telemetry_Daemon_Test, StopsCleanlyOnSigterm) {
    start_daemon(interface_name);
    ASSERT_NE(open_segment(), nullptr);
    daemon->send_signal(SIGTERM);
    EXPECT_EQ(daemon->wait(), 0);
    const auto result = CL_Shm_Segment::open(shm_name);
    ASSERT_TRUE(std::holds_alternative<ST_Shm_Error>(result));
    EXPECT_EQ(std::get<ST_Shm_Error>(result).code, E_Shm_Error::NotFound);
    daemon.reset();
}

TEST_F(CL_Telemetry_Daemon_Test, RefusesASecondDaemon) {
    start_daemon(interface_name);
    const auto segment = open_segment();
    ASSERT_NE(segment, nullptr);
    CL_Child_Process second{command(interface_name)};
    EXPECT_EQ(second.wait(), 1);
    EXPECT_TRUE(data_flows(*segment));
}

TEST_F(CL_Telemetry_Daemon_Test, RestartsAfterACrash) {
    start_daemon(interface_name);
    const auto old_segment = open_segment();
    ASSERT_NE(old_segment, nullptr);
    daemon->send_signal(SIGKILL);
    EXPECT_EQ(daemon->wait(), -SIGKILL);
    const auto& old_header = old_segment->layout()->header;
    const std::uint64_t last_heartbeat = old_header.heartbeat_ns.load();

    start_daemon(interface_name);
    const auto new_segment = open_segment(old_header.generation.load());
    ASSERT_NE(new_segment, nullptr);
    EXPECT_TRUE(data_flows(*new_segment));
    EXPECT_EQ(old_header.heartbeat_ns.load(), last_heartbeat);
}

TEST_F(CL_Telemetry_Daemon_Test, KeepsBeatingWithoutAnInterface) {
    start_daemon("tg_missing");
    const auto segment = open_segment();
    ASSERT_NE(segment, nullptr);
    const auto& heartbeat = segment->layout()->header.heartbeat_ns;
    for (int i = 0; i < 3; ++i) {
        const std::uint64_t previous = heartbeat.load();
        EXPECT_TRUE(wait_until([&] { return heartbeat.load() > previous; }));
    }
    daemon->send_signal(SIGTERM);
    EXPECT_EQ(daemon->wait(), 0);
    daemon.reset();
}

TEST_F(CL_Telemetry_Daemon_Test, ReconnectsWhenTheInterfaceComesBack) {
    if (!is_root()) {
        skip("needs root");
        return;
    }
    start_daemon(interface_name);
    const auto segment = open_segment();
    ASSERT_NE(segment, nullptr);
    ASSERT_TRUE(data_flows(*segment));

    ASSERT_TRUE(run_command("ip link set " + interface_name + " down"));
    std::this_thread::sleep_for(std::chrono::milliseconds{300});
    ASSERT_TRUE(run_command("ip link set " + interface_name + " up"));
    EXPECT_TRUE(data_flows(*segment));

    ASSERT_TRUE(run_command("ip link delete " + interface_name));
    std::this_thread::sleep_for(std::chrono::milliseconds{300});
    ASSERT_TRUE(run_command("ip link add " + interface_name + " type vcan"));
    ASSERT_TRUE(run_command("ip link set " + interface_name + " up"));
    EXPECT_TRUE(data_flows(*segment));
}

TEST_F(CL_Telemetry_Daemon_Test, RejectsWrongArguments) {
    const std::vector<std::vector<std::string>> wrong = {
        {}, {"--can"}, {"--verbose"}, {"--can", "vcan0", "--shm"}, {"--can", "vcan0", "--other"}};
    for (auto arguments : wrong) {
        arguments.insert(arguments.begin(), TG_TELEMETRY_DAEMON_PATH);
        CL_Child_Process process{arguments};
        EXPECT_EQ(process.wait(), 2);
    }
}

}  // namespace
