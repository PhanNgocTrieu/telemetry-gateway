// One writer process and several reader processes, as in the real system.
// TSan cannot see races between processes, so every sample carries a checksum.

#include "gateway/hal/unique_fd.hpp"
#include "gateway/ipc/broadcast_ring_reader.hpp"
#include "gateway/ipc/broadcast_ring_writer.hpp"
#include "gateway/ipc/shm_segment.hpp"
#include "ring_test_samples.hpp"

#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <string>
#include <variant>

#include <gtest/gtest.h>

namespace {

using gateway::hal::CL_Unique_Fd;
using gateway::ipc::CL_Broadcast_Ring_Reader;
using gateway::ipc::CL_Broadcast_Ring_Writer;
using gateway::ipc::CL_Shm_Segment;
using gateway::ipc::RING_CAPACITY;
using gateway::test::is_intact;
using gateway::test::LAST_SAMPLE_FLAG;
using gateway::test::make_sample;

constexpr std::uint64_t PHASE_SAMPLES = 500'000;
constexpr unsigned CHILD_TIME_LIMIT_S = 40;

struct ST_Report {
    std::uint64_t received = 0;
    std::uint64_t missed = 0;
    std::uint64_t torn = 0;
    std::uint64_t out_of_order = 0;
};

struct ST_Child {
    pid_t pid = -1;
    CL_Unique_Fd output{};  // One byte when attached, then an ST_Report
};

[[noreturn]] void run_reader(const std::string& name, int output) {
    ::alarm(CHILD_TIME_LIMIT_S);  // Never outlive a failed test
    const auto opened = CL_Shm_Segment::open(name);
    const auto* segment = std::get_if<CL_Shm_Segment>(&opened);
    if (segment == nullptr) {
        ::_exit(2);
    }
    CL_Broadcast_Ring_Reader reader{*segment->layout()};
    const char ready = 'R';
    if (::write(output, &ready, 1) != 1) {
        ::_exit(3);
    }

    ST_Report report;
    std::uint64_t next_minimum = 0;
    bool finished = false;
    while (!finished) {
        const auto sample = reader.read_next();
        if (!sample.has_value()) {
            ::sched_yield();
            continue;
        }
        ++report.received;
        report.torn += is_intact(*sample) ? 0U : 1U;
        report.out_of_order += (sample->timestamp_ns < next_minimum) ? 1U : 0U;
        next_minimum = sample->timestamp_ns + 1U;
        finished = (sample->flags == LAST_SAMPLE_FLAG);
    }
    report.missed = reader.missed_count();
    const bool sent = ::write(output, &report, sizeof(report)) == static_cast<ssize_t>(sizeof(report));
    ::_exit(sent ? 0 : 4);
}

class CL_Ring_Process_Test : public ::testing::Test {
protected:
    void TearDown() override {
        for (const auto& child : children) {
            if (child.pid > 0) {
                ::kill(child.pid, SIGKILL);
                ::waitpid(child.pid, nullptr, 0);
            }
        }
        ::shm_unlink((segment_name + ".lock").c_str());
    }

    void start_reader(ST_Child& child) {
        std::array<int, 2> ends{};
        ASSERT_EQ(::pipe(ends.data()), 0);
        child.output = CL_Unique_Fd{ends[0]};
        CL_Unique_Fd input{ends[1]};
        child.pid = ::fork();
        ASSERT_GE(child.pid, 0);
        if (child.pid == 0) {
            run_reader(segment_name, input.get());
        }
        input.reset();  // So that read() returns if the child dies
        char ready = '\0';
        ASSERT_EQ(::read(child.output.get(), &ready, 1), 1) << "reader did not attach";
    }

    static void expect_complete_report(ST_Child& child, std::uint64_t total, ST_Report& report) {
        ASSERT_EQ(::read(child.output.get(), &report, sizeof(report)),
                  static_cast<ssize_t>(sizeof(report)));
        int status = -1;
        ASSERT_EQ(::waitpid(child.pid, &status, 0), child.pid);
        child.pid = -1;
        EXPECT_EQ(status, 0);
        EXPECT_EQ(report.received + report.missed, total);
        EXPECT_EQ(report.torn, 0U);
        EXPECT_EQ(report.out_of_order, 0U);
        EXPECT_GT(report.received, 0U);
    }

    std::string segment_name = "/tg_process_test_" + std::to_string(::getpid());
    std::array<ST_Child, 4> children{};
};

TEST_F(CL_Ring_Process_Test, KilledAndFrozenReadersDoNotAffectTheOthers) {
    auto created = CL_Shm_Segment::create(segment_name);
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(created));
    auto& segment = std::get<CL_Shm_Segment>(created);
    CL_Broadcast_Ring_Writer writer{*segment.writable_layout()};
    for (auto& child : children) {
        ASSERT_NO_FATAL_FAILURE(start_reader(child));
    }
    ST_Child& killed = children[0];
    ST_Child& frozen = children[1];

    std::uint64_t published = 0;
    const auto publish_phase = [&] {
        for (std::uint64_t i = 0; i < PHASE_SAMPLES; ++i) {
            writer.publish(make_sample(published));
            ++published;
        }
    };

    publish_phase();

    int status = -1;
    ASSERT_EQ(::kill(killed.pid, SIGKILL), 0);
    ASSERT_EQ(::waitpid(killed.pid, &status, 0), killed.pid);
    EXPECT_TRUE(WIFSIGNALED(status));
    killed.pid = -1;
    publish_phase();

    ASSERT_EQ(::kill(frozen.pid, SIGSTOP), 0);
    ASSERT_EQ(::waitpid(frozen.pid, &status, WUNTRACED), frozen.pid);
    ASSERT_TRUE(WIFSTOPPED(status));
    publish_phase();
    ASSERT_EQ(::kill(frozen.pid, SIGCONT), 0);
    publish_phase();

    writer.publish(make_sample(published, LAST_SAMPLE_FLAG));
    ++published;

    ST_Report report;
    ASSERT_NO_FATAL_FAILURE(expect_complete_report(frozen, published, report));
    EXPECT_GE(report.missed, PHASE_SAMPLES - RING_CAPACITY);
    for (std::size_t i = 2; i < children.size(); ++i) {
        ASSERT_NO_FATAL_FAILURE(expect_complete_report(children[i], published, report));
    }
}

}  // namespace
