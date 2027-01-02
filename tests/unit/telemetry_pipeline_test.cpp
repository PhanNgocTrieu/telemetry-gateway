#include "app/telemetry_pipeline.h"

#include "can_sim_scenario.h"
#include "core/backoff.h"
#include "core/signals.h"
#include "fake_can_source.h"
#include "ipc/broadcast_ring_reader.h"

#include <cerrno>
#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

using gateway::core::NS_PER_MS;
using gateway::hal::E_Can_Event;
using gateway::hal::ST_Can_Event;
using gateway::tools::E_Scenario;

ST_Can_Event frame_event(const gateway::core::ST_Can_Frame& frame, std::uint64_t timestamp_ns) {
    ST_Can_Event event;
    event.type = E_Can_Event::Frame;
    event.frame = frame;
    event.timestamp_ns = timestamp_ns;
    return event;
}

ST_Can_Event temperature_event(std::uint8_t raw, std::uint64_t timestamp_ns) {
    gateway::core::ST_Can_Frame frame;
    frame.id = 0x102;
    frame.length = 1;
    frame.data[0] = raw;
    return frame_event(frame, timestamp_ns);
}

ST_Can_Event failure(int error) {
    ST_Can_Event event;
    event.type = E_Can_Event::Failed;
    event.system_error = error;
    return event;
}

class CL_Telemetry_Pipeline_Test : public ::testing::Test {
protected:
    std::unique_ptr<gateway::ipc::ST_Shm_Layout> layout =
        std::make_unique<gateway::ipc::ST_Shm_Layout>();
    gateway::test::CL_Fake_Can_Source source;
    gateway::app::CL_Telemetry_Pipeline pipeline{source, *layout};
    gateway::ipc::CL_Broadcast_Ring_Reader reader{*layout};
};

TEST_F(CL_Telemetry_Pipeline_Test, PublishesDecodedFramesInOrder) {
    source.set_events({temperature_event(0x41, 7), temperature_event(0x64, 8)});
    EXPECT_EQ(pipeline.process_available(), 0);
    const auto first = reader.read_next();
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->timestamp_ns, 7U);
    EXPECT_EQ(first->signal_id, 0x102U);
    EXPECT_EQ(first->value_milli, 25'000);
    const auto second = reader.read_next();
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->value_milli, 60'000);
    EXPECT_FALSE(reader.read_next().has_value());
    EXPECT_EQ(pipeline.published_count(), 2U);
}

TEST_F(CL_Telemetry_Pipeline_Test, PublishesOnlyGoodFramesAndCountsTheOthers) {
    std::vector<ST_Can_Event> events;
    gateway::tools::CL_Can_Scenario scenario{E_Scenario::BadCrc};
    for (std::uint64_t ms = 0; ms < 1000U; ++ms) {
        for (const auto& frame : scenario.next_ms()) {
            events.push_back(frame_event(frame, ms * NS_PER_MS));
        }
    }
    source.set_events(events);
    source.set_dropped_count(5);
    while (source.remaining() > 0U) {
        ASSERT_EQ(pipeline.process_available(), 0);
    }
    EXPECT_EQ(layout->header.heartbeat_ns.load(), 0U);
    pipeline.beat(99);
    EXPECT_EQ(pipeline.published_count(), 92U);
    EXPECT_EQ(layout->header.write_index.load(), 92U);
    EXPECT_EQ(layout->header.rejected_count.load(), 10U);
    EXPECT_EQ(layout->header.lost_count.load(), 9U);
    EXPECT_EQ(layout->header.dropped_count.load(), 5U);
    EXPECT_EQ(layout->header.heartbeat_ns.load(), 99U);
}

TEST_F(CL_Telemetry_Pipeline_Test, LimitsTheWorkPerCall) {
    source.set_events(std::vector<ST_Can_Event>(1000, temperature_event(0x41, 1)));
    EXPECT_EQ(pipeline.process_available(), 0);
    EXPECT_GT(source.remaining(), 0U);
    EXPECT_LT(source.remaining(), 1000U);
}

TEST_F(CL_Telemetry_Pipeline_Test, ReportsAFailureAfterPublishingEarlierFrames) {
    source.set_events({temperature_event(0x41, 1), failure(ENETDOWN)});
    EXPECT_EQ(pipeline.process_available(), ENETDOWN);
    EXPECT_EQ(pipeline.published_count(), 1U);
    source.set_events({failure(0)});
    EXPECT_NE(pipeline.process_available(), 0);
}

TEST_F(CL_Telemetry_Pipeline_Test, AcceptsAnyCounterAfterAReopen) {
    gateway::tools::CL_Can_Scenario scenario{E_Scenario::Normal};
    const auto speed = frame_event(scenario.next_ms().front(), 1);
    source.set_events({speed, speed});
    EXPECT_EQ(pipeline.process_available(), 0);
    EXPECT_EQ(pipeline.published_count(), 1U);  // The second is a repeat
    pipeline.on_source_reopened();
    source.set_events({speed});
    EXPECT_EQ(pipeline.process_available(), 0);
    EXPECT_EQ(pipeline.published_count(), 2U);
}

TEST(Backoff, DoublesUpToTheMaximumAndResets) {
    gateway::core::CL_Backoff backoff{100, 700};
    EXPECT_EQ(backoff.next_delay_ns(), 100U);
    EXPECT_EQ(backoff.next_delay_ns(), 200U);
    EXPECT_EQ(backoff.next_delay_ns(), 400U);
    EXPECT_EQ(backoff.next_delay_ns(), 700U);
    EXPECT_EQ(backoff.next_delay_ns(), 700U);
    backoff.reset();
    EXPECT_EQ(backoff.next_delay_ns(), 100U);
}

}  // namespace
