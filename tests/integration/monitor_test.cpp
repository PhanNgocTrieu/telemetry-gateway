// The whole chain: can-sim, vcan, telemetry daemon, shared memory, CLI.
// These are the rows of README section 6 that concern the CLI.

#include "can_interface_test.h"
#include "child_process.h"

#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using gateway::test::CL_Child_Process;

class CL_Monitor_Test : public gateway::test::CL_Can_Interface_Test {
protected:
    void SetUp() override {
        CL_Can_Interface_Test::SetUp();
        if (!IsSkipped() && !HasFatalFailure()) {
            start_daemon();
        }
    }

    void TearDown() override {
        daemon.reset();
        ::shm_unlink(shm_name.c_str());
        ::shm_unlink((shm_name + ".lock").c_str());
        CL_Can_Interface_Test::TearDown();
    }

    // Returns once the daemon reads from the interface.
    void start_daemon() {
        daemon = std::make_unique<CL_Child_Process>(std::vector<std::string>{
            TG_TELEMETRY_DAEMON_PATH, "--can", interface_name, "--shm", shm_name});
        ASSERT_TRUE(daemon->wait_for_output("reading " + interface_name));
    }

    std::unique_ptr<CL_Child_Process> start_monitor() const {
        auto monitor = std::make_unique<CL_Child_Process>(
            std::vector<std::string>{TG_MONITOR_PATH, "--shm", shm_name});
        EXPECT_TRUE(monitor->wait_for_output("Telemetry daemon: LIVE"));
        return monitor;
    }

    std::vector<std::string> can_sim(const std::string& scenario, int seconds) const {
        return {TG_CAN_SIM_PATH, "--can",      interface_name,          "--scenario",
                scenario,        "--duration", std::to_string(seconds), "--show", "none"};
    }

    std::string shm_name = "/tg_monitor_test_" + std::to_string(::getpid());
    std::unique_ptr<CL_Child_Process> daemon;
};

TEST_F(CL_Monitor_Test, TwoMonitorsShowTheSameCorrectValues) {
    const auto first = start_monitor();
    const auto second = start_monitor();
    CL_Child_Process sim{can_sim("malformed", 2)};
    EXPECT_EQ(sim.wait(), 0);
    for (const auto& monitor : {first.get(), second.get()}) {
        // The last frames of the drive cycle, sent at 1.98 s.
        EXPECT_TRUE(monitor->wait_for_output("11.88 km/h"));
        EXPECT_TRUE(monitor->wait_for_output("1782.00 rpm"));
        EXPECT_TRUE(monitor->wait_for_output("25.00 \u00B0C"));
        EXPECT_TRUE(monitor->wait_for_output("received 204, missed 0"));
        EXPECT_TRUE(monitor->wait_for_output("rejected 20, lost 0, dropped 0"));
        monitor->send_signal(SIGTERM);
        EXPECT_EQ(monitor->wait(), 0);
    }
}

TEST_F(CL_Monitor_Test, KillingAMonitorDoesNotAffectTheOthers) {
    const auto killed = start_monitor();
    const auto other = start_monitor();
    CL_Child_Process sim{can_sim("normal", 2)};
    std::this_thread::sleep_for(std::chrono::milliseconds{500});
    killed->send_signal(SIGKILL);
    EXPECT_EQ(killed->wait(), -SIGKILL);
    EXPECT_EQ(sim.wait(), 0);
    EXPECT_TRUE(other->wait_for_output("received 204, missed 0"));
}

TEST_F(CL_Monitor_Test, AFrozenMonitorReportsWhatItMissedAndContinues) {
    const auto frozen = start_monitor();
    const auto other = start_monitor();
    CL_Child_Process sim{can_sim("burst", 5)};
    ASSERT_TRUE(frozen->wait_for_output("km/h"));
    frozen->send_signal(SIGSTOP);
    std::this_thread::sleep_for(std::chrono::seconds{3});
    frozen->send_signal(SIGCONT);
    EXPECT_EQ(sim.wait(), 0);
    // 5000 speed, 5000 rpm and 10 temperature samples.
    EXPECT_TRUE(other->wait_for_output("received 10010, missed 0"));
    ASSERT_TRUE(frozen->wait_for_output("29.99 km/h"));  // The last value
    ASSERT_TRUE(frozen->wait_for_output("missed "));
    EXPECT_NE(frozen->next_character(), '0');
}

TEST_F(CL_Monitor_Test, RecoversWhenTheDaemonIsRestarted) {
    const auto monitor = start_monitor();
    daemon->send_signal(SIGKILL);
    EXPECT_EQ(daemon->wait(), -SIGKILL);
    EXPECT_TRUE(monitor->wait_for_output("Telemetry daemon: STALE"));
    ASSERT_NO_FATAL_FAILURE(start_daemon());
    EXPECT_TRUE(monitor->wait_for_output("Telemetry daemon: LIVE"));
    CL_Child_Process sim{can_sim("normal", 1)};
    EXPECT_EQ(sim.wait(), 0);
    EXPECT_TRUE(monitor->wait_for_output("received 102, missed 0"));
}

TEST_F(CL_Monitor_Test, RejectsWrongArguments) {
    for (const auto* const argument : {"--shm", "--other"}) {
        CL_Child_Process monitor{{TG_MONITOR_PATH, argument}};
        EXPECT_EQ(monitor.wait(), 2);
    }
}

}  // namespace
