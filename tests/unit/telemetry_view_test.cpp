#include "app/telemetry_view.h"

#include "app/monitor_text.h"
#include "core/signals.h"
#include "core/value_text.h"
#include "ipc/broadcast_ring_writer.h"
#include "ipc/shm_segment.h"

#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>

#include <gtest/gtest.h>

namespace {

using gateway::app::CL_Telemetry_View;
using gateway::app::E_Link_State;
using gateway::app::monitor_lines;
using gateway::core::NS_PER_MS;
using gateway::ipc::CL_Broadcast_Ring_Writer;
using gateway::ipc::CL_Shm_Segment;
using gateway::ipc::RING_CAPACITY;
using gateway::ipc::ST_Sample;

constexpr std::uint64_t START_NS = 1'000'000 * NS_PER_MS;

// Acts as the telemetry daemon.
struct ST_Daemon {
    explicit ST_Daemon(const std::string& name)
        : segment{std::get<CL_Shm_Segment>(CL_Shm_Segment::create(name))},
          writer{*segment.writable_layout()} {}
    void beat(std::uint64_t now_ns) { segment.writable_layout()->header.heartbeat_ns.store(now_ns); }
    CL_Shm_Segment segment;
    CL_Broadcast_Ring_Writer writer;
};

class CL_Telemetry_View_Test : public ::testing::Test {
protected:
    void TearDown() override {
        daemon.reset();
        ::shm_unlink(shm_name.c_str());
        ::shm_unlink((shm_name + ".lock").c_str());
    }

    void start_daemon() {
        daemon.reset();
        daemon = std::make_unique<ST_Daemon>(shm_name);
        daemon->beat(now_ns);
    }

    void advance(std::uint64_t duration_ms) { now_ns += duration_ms * NS_PER_MS; }

    std::string text() const {
        std::string result;
        for (const auto& line : monitor_lines(view, now_ns)) {
            result += line + '\n';
        }
        return result;
    }

    bool shows(const std::string& expected) const {
        return text().find(expected) != std::string::npos;
    }

    std::string shm_name = "/tg_view_test_" + std::to_string(::getpid());
    std::unique_ptr<ST_Daemon> daemon;
    CL_Telemetry_View view{shm_name};
    std::uint64_t now_ns = START_NS;
};

TEST_F(CL_Telemetry_View_Test, WaitsForTheDaemonThenAttaches) {
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Waiting);
    EXPECT_TRUE(shows("WAITING for the telemetry daemon"));
    start_daemon();
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Live);
    EXPECT_TRUE(shows("Telemetry daemon: LIVE"));
    EXPECT_FALSE(view.latest(0).has_value());
}

TEST_F(CL_Telemetry_View_Test, ShowsTheNewestValueOfEachSignal) {
    start_daemon();
    view.update(now_ns);
    daemon->writer.publish(ST_Sample{now_ns, 0x100, 0, 99'000});
    daemon->writer.publish(ST_Sample{now_ns, 0x100, 0, 100'000});
    daemon->writer.publish(ST_Sample{now_ns, 0x101, 0, 3'000'250});
    daemon->writer.publish(ST_Sample{now_ns, 0x102, 0, -40'000});
    advance(50);
    view.update(now_ns);
    EXPECT_EQ(view.received_count(), 4U);
    EXPECT_TRUE(shows("VehicleSpeed       100.00 km/h   0.0 s ago\n")) << text();
    EXPECT_TRUE(shows("EngineRpm         3000.25 rpm    0.0 s ago\n")) << text();
    EXPECT_TRUE(shows("BatteryTemp        -40.00 \u00B0C     0.0 s ago\n")) << text();
}

TEST_F(CL_Telemetry_View_Test, MarksAValueOlderThanItsTimeout) {
    start_daemon();
    view.update(now_ns);
    daemon->writer.publish(ST_Sample{now_ns, 0x100, 0, 100'000});
    advance(100);
    daemon->beat(now_ns);
    view.update(now_ns);
    EXPECT_FALSE(shows("OLD"));
    advance(1);
    EXPECT_TRUE(shows("0.1 s ago  OLD"));
}

TEST_F(CL_Telemetry_View_Test, BecomesStaleAndRecoversWithAFrozenDaemon) {
    start_daemon();
    view.update(now_ns);
    advance(1000);
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Live);
    advance(500);
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Stale);
    EXPECT_TRUE(shows("STALE: no heartbeat for 1.5 s"));

    daemon->beat(now_ns);
    daemon->writer.publish(ST_Sample{now_ns, 0x100, 0, 5'000});
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Live);
    EXPECT_EQ(view.received_count(), 1U);  // The same segment, so nothing is skipped
}

TEST_F(CL_Telemetry_View_Test, AttachesAgainAfterARestart) {
    start_daemon();
    view.update(now_ns);
    for (std::uint64_t i = 0; i <= RING_CAPACITY; ++i) {
        daemon->writer.publish(ST_Sample{now_ns, 0x100, 0, 1'000});
    }
    view.update(now_ns);
    const std::uint64_t received = view.received_count();
    const std::uint64_t missed = view.missed_count();
    EXPECT_GT(missed, 0U);
    EXPECT_EQ(received + missed, RING_CAPACITY + 1U);

    daemon.reset();
    advance(1100);
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Stale);
    start_daemon();
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Live);
    daemon->writer.publish(ST_Sample{now_ns, 0x100, 0, 2'000});
    view.update(now_ns);
    EXPECT_EQ(view.latest(0)->value_milli, 2'000);
    EXPECT_EQ(view.received_count(), received + 1U);
    EXPECT_EQ(view.missed_count(), missed);
}

TEST_F(CL_Telemetry_View_Test, AHeartbeatNewerThanNowIsLive) {
    start_daemon();
    daemon->beat(now_ns + 1U);
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Live);
    EXPECT_EQ(view.heartbeat_age_ns(), 0U);
}

TEST_F(CL_Telemetry_View_Test, ReportsAnotherLayoutVersion) {
    start_daemon();
    daemon->segment.writable_layout()->header.version.store(77);
    view.update(now_ns);
    EXPECT_EQ(view.state(), E_Link_State::Waiting);
    EXPECT_TRUE(shows("the daemon uses layout version 77, this program needs " +
                      std::to_string(gateway::ipc::SHM_VERSION)));
}

TEST_F(CL_Telemetry_View_Test, ShowsTheDaemonCounters) {
    start_daemon();
    auto& header = daemon->segment.writable_layout()->header;
    header.rejected_count.store(3);
    header.lost_count.store(2);
    header.dropped_count.store(1);
    const std::size_t lines_before = monitor_lines(view, now_ns).size();
    view.update(now_ns);
    EXPECT_TRUE(shows("rejected 3, lost 2, dropped 1"));
    EXPECT_EQ(monitor_lines(view, now_ns).size(), lines_before);
}

TEST(ValueText, WritesTwoDecimals) {
    using gateway::core::value_to_text;
    EXPECT_EQ(value_to_text(100'000), "100.00");
    EXPECT_EQ(value_to_text(10), "0.01");
    EXPECT_EQ(value_to_text(3'000'250), "3000.25");
    EXPECT_EQ(value_to_text(-40'000), "-40.00");
    EXPECT_EQ(value_to_text(-500), "-0.50");
}

}  // namespace
