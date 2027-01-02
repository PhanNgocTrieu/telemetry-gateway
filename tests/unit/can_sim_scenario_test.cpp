// Every scenario is checked with the real decoder, without a CAN interface.

#include "can_sim_scenario.h"
#include "core/can_decoder.h"
#include "core/signals.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <vector>

#include <gtest/gtest.h>

namespace {

using gateway::core::BATTERY_TEMP;
using gateway::core::CL_Can_Decoder;
using gateway::core::E_Decode_Status;
using gateway::core::ENGINE_RPM;
using gateway::core::NS_PER_MS;
using gateway::core::VEHICLE_SPEED;
using gateway::tools::CL_Can_Scenario;
using gateway::tools::E_Scenario;
using gateway::tools::parse_scenario;

struct ST_Value {
    std::uint64_t time_ms;
    std::int64_t value_milli;
};

struct ST_Recording {
    std::map<std::uint32_t, std::vector<ST_Value>> values;  // Valid samples by signal ID
    CL_Can_Decoder decoder;

    std::uint64_t longest_gap_ms(std::uint32_t signal_id) const {
        const auto& samples = values.at(signal_id);
        std::uint64_t longest = 0;
        for (std::size_t i = 1; i < samples.size(); ++i) {
            longest = std::max(longest, samples[i].time_ms - samples[i - 1].time_ms);
        }
        return longest;
    }
    std::int64_t maximum(std::uint32_t signal_id) const {
        const auto& samples = values.at(signal_id);
        return std::max_element(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
                   return a.value_milli < b.value_milli;
               })->value_milli;
    }
};

ST_Recording record(E_Scenario type, std::uint64_t duration_ms) {
    ST_Recording recording;
    CL_Can_Scenario scenario{type};
    for (std::uint64_t ms = 0; ms < duration_ms; ++ms) {
        for (const auto& frame : scenario.next_ms()) {
            const auto result = recording.decoder.decode(frame, ms * NS_PER_MS);
            if (result.status == E_Decode_Status::Ok) {
                recording.values[result.signal_id].push_back({ms, result.value_milli});
            }
        }
    }
    return recording;
}

TEST(CanSimScenario, ParsesEveryName) {
    EXPECT_EQ(parse_scenario("normal"), E_Scenario::Normal);
    EXPECT_EQ(parse_scenario("overheat"), E_Scenario::Overheat);
    EXPECT_EQ(parse_scenario("silence"), E_Scenario::Silence);
    EXPECT_EQ(parse_scenario("malformed"), E_Scenario::Malformed);
    EXPECT_EQ(parse_scenario("bad-crc"), E_Scenario::BadCrc);
    EXPECT_EQ(parse_scenario("burst"), E_Scenario::Burst);
    EXPECT_FALSE(parse_scenario("").has_value());
    EXPECT_FALSE(parse_scenario("Normal").has_value());
}

TEST(CanSimScenario, NormalSendsEverySignalAtItsPeriod) {
    const auto recording = record(E_Scenario::Normal, 60'000);
    EXPECT_EQ(recording.decoder.rejected_count(), 0U);
    EXPECT_EQ(recording.decoder.lost_count(), 0U);
    EXPECT_EQ(recording.values.at(VEHICLE_SPEED.can_id).size(), 3000U);
    EXPECT_EQ(recording.values.at(ENGINE_RPM.can_id).size(), 3000U);
    EXPECT_EQ(recording.values.at(BATTERY_TEMP.can_id).size(), 120U);
    for (const auto& spec : gateway::core::SIGNALS) {
        EXPECT_EQ(recording.longest_gap_ms(spec.can_id), spec.period_ns / NS_PER_MS);
    }
}

TEST(CanSimScenario, NormalLooksLikeADrive) {
    const auto recording = record(E_Scenario::Normal, 180'000);
    EXPECT_EQ(recording.maximum(VEHICLE_SPEED.can_id), 120'000);
    EXPECT_LT(recording.maximum(BATTERY_TEMP.can_id), 60'000);
    const auto& speeds = recording.values.at(VEHICLE_SPEED.can_id);
    EXPECT_EQ(speeds.front().value_milli, 0);
    for (std::size_t i = 1; i < speeds.size(); ++i) {
        ASSERT_LE(std::abs(speeds[i].value_milli - speeds[i - 1].value_milli), 200);
    }
    for (const auto& rpm : recording.values.at(ENGINE_RPM.can_id)) {
        ASSERT_GE(rpm.value_milli, 800'000);
        ASSERT_LE(rpm.value_milli, 4'000'000);
    }
}

TEST(CanSimScenario, OverheatCrossesBothThresholds) {
    const auto recording = record(E_Scenario::Overheat, 25'000);
    const auto& samples = recording.values.at(BATTERY_TEMP.can_id);
    EXPECT_LT(samples.front().value_milli, 55'000);
    const auto raised = std::find_if(samples.begin(), samples.end(),
                                     [](const auto& item) { return item.value_milli >= 60'000; });
    ASSERT_NE(raised, samples.end());
    EXPECT_NE(std::find_if(raised, samples.end(),
                           [](const auto& item) { return item.value_milli <= 55'000; }),
              samples.end());
    EXPECT_EQ(recording.decoder.rejected_count(), 0U);
}

TEST(CanSimScenario, SilenceIsLongerThanEveryTimeoutAndTrafficReturns) {
    const auto recording = record(E_Scenario::Silence, 15'000);
    for (const auto& spec : gateway::core::SIGNALS) {
        EXPECT_GT(recording.longest_gap_ms(spec.can_id), spec.timeout_ns / NS_PER_MS);
        EXPECT_GE(recording.values.at(spec.can_id).back().time_ms, 14'000U);
    }
    EXPECT_EQ(recording.decoder.rejected_count(), 0U);
}

TEST(CanSimScenario, MalformedFramesDoNotAffectTheGoodOnes) {
    const auto recording = record(E_Scenario::Malformed, 4000);
    EXPECT_EQ(recording.decoder.rejected_count(E_Decode_Status::WrongLength), 10U);
    EXPECT_EQ(recording.decoder.rejected_count(E_Decode_Status::UnsupportedFrame), 20U);
    EXPECT_EQ(recording.decoder.rejected_count(E_Decode_Status::RepeatedCounter), 10U);
    EXPECT_EQ(recording.decoder.rejected_count(), 40U);
    EXPECT_EQ(recording.decoder.lost_count(), 0U);
    EXPECT_EQ(recording.values.at(VEHICLE_SPEED.can_id).size(), 200U);
    EXPECT_EQ(recording.values.at(ENGINE_RPM.can_id).size(), 200U);
}

TEST(CanSimScenario, BadCrcNeverCausesATimeout) {
    const auto recording = record(E_Scenario::BadCrc, 10'000);
    EXPECT_EQ(recording.decoder.rejected_count(E_Decode_Status::BadCrc), 100U);
    EXPECT_EQ(recording.decoder.rejected_count(), 100U);
    EXPECT_EQ(recording.values.at(VEHICLE_SPEED.can_id).size(), 400U);
    EXPECT_LE(recording.longest_gap_ms(VEHICLE_SPEED.can_id), VEHICLE_SPEED.timeout_ns / NS_PER_MS);
    EXPECT_EQ(recording.values.at(ENGINE_RPM.can_id).size(), 500U);
}

TEST(CanSimScenario, BurstSendsAtLeast1000ValidFramesPerSecond) {
    const auto recording = record(E_Scenario::Burst, 1000);
    EXPECT_EQ(recording.decoder.rejected_count(), 0U);
    EXPECT_EQ(recording.decoder.lost_count(), 0U);
    EXPECT_GE(recording.values.at(VEHICLE_SPEED.can_id).size() +
                  recording.values.at(ENGINE_RPM.can_id).size(),
              1000U);
}

}  // namespace
