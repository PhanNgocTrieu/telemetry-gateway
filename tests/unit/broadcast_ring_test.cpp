#include "gateway/ipc/broadcast_ring_reader.hpp"
#include "gateway/ipc/broadcast_ring_writer.hpp"
#include "ring_test_samples.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using gateway::ipc::CL_Broadcast_Ring_Reader;
using gateway::ipc::CL_Broadcast_Ring_Writer;
using gateway::ipc::RING_CAPACITY;
using gateway::ipc::ST_Sample;
using gateway::ipc::ST_Shm_Layout;
using gateway::test::is_intact;
using gateway::test::make_sample;

class CL_Broadcast_Ring_Test : public ::testing::Test {
protected:
    void publish(std::uint64_t count) {
        for (std::uint64_t i = 0; i < count; ++i) {
            writer.publish(make_sample(published));
            ++published;
        }
    }

    // Reads everything available and checks that the samples are consecutive.
    static std::uint64_t drain(CL_Broadcast_Ring_Reader& reader, std::uint64_t first_index) {
        std::uint64_t count = 0;
        while (const auto sample = reader.read_next()) {
            EXPECT_EQ(sample->timestamp_ns, first_index + count);
            EXPECT_TRUE(is_intact(*sample));
            ++count;
        }
        return count;
    }

    std::unique_ptr<ST_Shm_Layout> layout = std::make_unique<ST_Shm_Layout>();
    CL_Broadcast_Ring_Writer writer{*layout};
    std::uint64_t published = 0;
};

TEST_F(CL_Broadcast_Ring_Test, EmptyRingHasNoSample) {
    CL_Broadcast_Ring_Reader reader{*layout};
    EXPECT_FALSE(reader.read_next().has_value());
    EXPECT_EQ(reader.missed_count(), 0U);
}

TEST_F(CL_Broadcast_Ring_Test, KeepsEveryField) {
    CL_Broadcast_Ring_Reader reader{*layout};
    constexpr auto MAX_U64 = std::numeric_limits<std::uint64_t>::max();
    constexpr auto MAX_U32 = std::numeric_limits<std::uint32_t>::max();
    writer.publish(ST_Sample{1U, 0x102U, 0U, -40'000});
    writer.publish(ST_Sample{MAX_U64, MAX_U32, 0U, std::numeric_limits<std::int64_t>::min()});
    writer.publish(ST_Sample{0U, 0U, MAX_U32, std::numeric_limits<std::int64_t>::max()});

    const auto cold = reader.read_next();
    ASSERT_TRUE(cold.has_value());
    EXPECT_EQ(cold->timestamp_ns, 1U);
    EXPECT_EQ(cold->signal_id, 0x102U);
    EXPECT_EQ(cold->flags, 0U);
    EXPECT_EQ(cold->value_milli, -40'000);

    const auto lowest = reader.read_next();
    ASSERT_TRUE(lowest.has_value());
    EXPECT_EQ(lowest->timestamp_ns, MAX_U64);
    EXPECT_EQ(lowest->signal_id, MAX_U32);
    EXPECT_EQ(lowest->flags, 0U);
    EXPECT_EQ(lowest->value_milli, std::numeric_limits<std::int64_t>::min());

    const auto highest = reader.read_next();
    ASSERT_TRUE(highest.has_value());
    EXPECT_EQ(highest->signal_id, 0U);
    EXPECT_EQ(highest->flags, MAX_U32);
    EXPECT_EQ(highest->value_milli, std::numeric_limits<std::int64_t>::max());
}

TEST_F(CL_Broadcast_Ring_Test, NewReaderSeesOnlyNewSamples) {
    publish(5);
    CL_Broadcast_Ring_Reader reader{*layout};
    EXPECT_FALSE(reader.read_next().has_value());
    publish(2);
    EXPECT_EQ(drain(reader, 5), 2U);
    EXPECT_EQ(reader.missed_count(), 0U);
}

TEST_F(CL_Broadcast_Ring_Test, ReadersAreIndependent) {
    CL_Broadcast_Ring_Reader first{*layout};
    CL_Broadcast_Ring_Reader second{*layout};
    publish(10);
    EXPECT_EQ(drain(first, 0), 10U);
    EXPECT_EQ(drain(second, 0), 10U);
}

TEST_F(CL_Broadcast_Ring_Test, ExactlyFullRingLosesNothing) {
    CL_Broadcast_Ring_Reader reader{*layout};
    publish(RING_CAPACITY);
    EXPECT_EQ(drain(reader, 0), RING_CAPACITY);
    EXPECT_EQ(reader.missed_count(), 0U);
}

TEST_F(CL_Broadcast_Ring_Test, OverwrittenReaderResumesHalfARingBehind) {
    CL_Broadcast_Ring_Reader reader{*layout};
    publish(RING_CAPACITY + 1U);
    const std::uint64_t resume_at = (RING_CAPACITY / 2U) + 1U;
    EXPECT_EQ(drain(reader, resume_at), RING_CAPACITY / 2U);
    EXPECT_EQ(reader.missed_count(), resume_at);
}

TEST_F(CL_Broadcast_Ring_Test, CountsSamplesMissedOverManyLaps) {
    CL_Broadcast_Ring_Reader reader{*layout};
    std::uint64_t received = 0;
    for (std::uint64_t round = 0; round < 3U; ++round) {
        publish((5U * RING_CAPACITY) + 7U);
        received += drain(reader, published - (RING_CAPACITY / 2U));
        EXPECT_EQ(received + reader.missed_count(), published);
    }
}

TEST_F(CL_Broadcast_Ring_Test, HalfWrittenSampleIsNotReady) {
    CL_Broadcast_Ring_Reader reader{*layout};
    layout->slots[0].seq.store(1U);
    EXPECT_FALSE(reader.read_next().has_value());
    EXPECT_EQ(reader.missed_count(), 0U);
    publish(1);
    EXPECT_EQ(drain(reader, 0), 1U);
}

TEST_F(CL_Broadcast_Ring_Test, SampleBeingOverwrittenIsSkipped) {
    CL_Broadcast_Ring_Reader reader{*layout};
    publish(RING_CAPACITY);
    layout->slots[0].seq.store((2U * RING_CAPACITY) + 1U);
    EXPECT_EQ(drain(reader, RING_CAPACITY / 2U), RING_CAPACITY / 2U);
    EXPECT_EQ(reader.missed_count(), RING_CAPACITY / 2U);
}

// A weakly ordered CPU can show a reader the new seq before the new write_index.
TEST_F(CL_Broadcast_Ring_Test, OldWriteIndexDoesNotMoveTheReaderBack) {
    CL_Broadcast_Ring_Reader reader{*layout};
    publish(RING_CAPACITY + 1U);
    layout->header.write_index.store(1U);
    const std::uint64_t resume_at = (RING_CAPACITY / 2U) + 1U;
    EXPECT_EQ(drain(reader, resume_at), RING_CAPACITY / 2U);
    EXPECT_EQ(reader.missed_count(), resume_at);
}

// Readers rely on this mark to detect an overwrite. The stress test below hits
// that moment only by luck, so watch for the mark directly.
TEST_F(CL_Broadcast_Ring_Test, SlotIsMarkedWhileItIsWritten) {
    std::atomic<bool> stop{false};
    std::atomic<bool> mark_seen{false};
    std::thread observer{[&] {
        while (!stop.load() && !mark_seen.load()) {
            mark_seen.store((layout->slots[0].seq.load() % 2U) == 1U);
        }
    }};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (!mark_seen.load() && (std::chrono::steady_clock::now() < deadline)) {
        publish(RING_CAPACITY);
    }
    stop.store(true);
    observer.join();
    EXPECT_TRUE(mark_seen.load());
}

// Run under TSan. The late reader is certain to be overwritten. The edge reader
// waits until its slot is about to be overwritten, so it often reads during the
// overwrite. It starts up to 63 samples early, because write_index reaches it late.
TEST_F(CL_Broadcast_Ring_Test, ConcurrentReadersNeverSeeATornSample) {
    constexpr std::uint64_t SAMPLE_COUNT = 1'000'000;
    struct ST_Report {
        std::uint64_t received = 0;
        std::uint64_t missed = 0;
        std::uint64_t torn = 0;
        std::uint64_t out_of_order = 0;
    };
    constexpr std::size_t LATE_READER = 2;
    constexpr std::size_t EDGE_READER = 3;
    std::array<ST_Report, 4> reports{};
    std::atomic<std::size_t> attached{0};

    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < reports.size(); ++i) {
        threads.emplace_back([&, i] {
            CL_Broadcast_Ring_Reader reader{*layout};
            ++attached;
            const auto& write_index = layout->header.write_index;
            while ((i == LATE_READER) && (write_index.load() < (4U * RING_CAPACITY))) {
                std::this_thread::yield();
            }
            ST_Report& report = reports[i];
            std::uint64_t next_minimum = 0;
            while ((report.received + reader.missed_count()) < SAMPLE_COUNT) {
                const std::uint64_t position = report.received + reader.missed_count();
                const std::uint64_t lead = report.received % 64U;
                const std::uint64_t edge =
                    std::min(position + RING_CAPACITY - lead, SAMPLE_COUNT);
                while ((i == EDGE_READER) && (write_index.load() < edge)) {
                    // Spin: yielding would miss the moment.
                }
                const auto sample = reader.read_next();
                if (!sample.has_value()) {
                    std::this_thread::yield();
                    continue;
                }
                ++report.received;
                report.torn += is_intact(*sample) ? 0U : 1U;
                report.out_of_order += (sample->timestamp_ns < next_minimum) ? 1U : 0U;
                next_minimum = sample->timestamp_ns + 1U;
            }
            report.missed = reader.missed_count();
        });
    }
    while (attached.load() < reports.size()) {
        std::this_thread::yield();
    }
    publish(SAMPLE_COUNT);
    for (auto& thread : threads) {
        thread.join();
    }

    for (const auto& report : reports) {
        EXPECT_EQ(report.received + report.missed, SAMPLE_COUNT);
        EXPECT_EQ(report.torn, 0U);
        EXPECT_EQ(report.out_of_order, 0U);
        EXPECT_GT(report.received, 0U);
    }
    EXPECT_GT(reports[LATE_READER].missed, 0U);
    EXPECT_GT(reports[EDGE_READER].missed, 0U);
}

}  // namespace
