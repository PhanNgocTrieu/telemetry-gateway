#include "hal/event_loop.h"

#include "hal/monotonic_clock.h"
#include "hal/timer.h"
#include "hal/unique_fd.h"

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdint>

#include <gtest/gtest.h>

namespace {

using gateway::hal::CL_Event_Loop;
using gateway::hal::CL_Timer;
using gateway::hal::CL_Unique_Fd;
using gateway::hal::monotonic_now_ns;

constexpr std::uint64_t NS_PER_MS = 1'000'000;

struct ST_Pipe {
    ST_Pipe() {
        std::array<int, 2> ends{};
        EXPECT_EQ(::pipe2(ends.data(), O_NONBLOCK | O_CLOEXEC), 0);
        output = CL_Unique_Fd{ends[0]};
        input = CL_Unique_Fd{ends[1]};
    }
    void send() const { EXPECT_EQ(::write(input.get(), "x", 1), 1); }
    void receive() const {
        char byte = '\0';
        EXPECT_EQ(::read(output.get(), &byte, 1), 1);
    }
    CL_Unique_Fd output;
    CL_Unique_Fd input;
};

TEST(EventLoop, RunsTheHandlerOfAReadyDescriptor) {
    CL_Event_Loop loop;
    ASSERT_TRUE(loop.is_valid());
    const ST_Pipe ready;
    const ST_Pipe idle;
    int ready_calls = 0;
    int idle_calls = 0;
    ASSERT_EQ(loop.add(ready.output.get(), [&] { ready.receive(); ++ready_calls; }), 0);
    ASSERT_EQ(loop.add(idle.output.get(), [&] { ++idle_calls; }), 0);
    EXPECT_EQ(loop.run_once(0), 0);
    EXPECT_EQ(ready_calls, 0);
    ready.send();
    EXPECT_EQ(loop.run_once(1000), 0);
    EXPECT_EQ(loop.run_once(0), 0);
    EXPECT_EQ(ready_calls, 1);
    EXPECT_EQ(idle_calls, 0);
}

TEST(EventLoop, RunsTheHandlerWhenTheOtherEndCloses) {
    CL_Event_Loop loop;
    ST_Pipe pipe;
    int calls = 0;
    ASSERT_EQ(loop.add(pipe.output.get(), [&] { ++calls; }), 0);
    pipe.input.reset();
    EXPECT_EQ(loop.run_once(1000), 0);
    EXPECT_EQ(calls, 1);
}

TEST(EventLoop, HandlerCanRemoveItself) {
    CL_Event_Loop loop;
    const ST_Pipe pipe;
    int calls = 0;
    const int fd = pipe.output.get();
    ASSERT_EQ(loop.add(fd, [&loop, &calls, fd] {
        loop.remove(fd);
        ++calls;  // Uses the captures after removal; ASan checks this
    }), 0);
    pipe.send();
    EXPECT_EQ(loop.run_once(1000), 0);
    EXPECT_EQ(loop.run_once(0), 0);
    EXPECT_EQ(calls, 1);
}

TEST(EventLoop, RemovedDescriptorIsSkippedInTheSameRound) {
    CL_Event_Loop loop;
    const ST_Pipe first;
    const ST_Pipe second;
    int calls = 0;
    ASSERT_EQ(loop.add(first.output.get(), [&] { ++calls; loop.remove(second.output.get()); }), 0);
    ASSERT_EQ(loop.add(second.output.get(), [&] { ++calls; loop.remove(first.output.get()); }), 0);
    first.send();
    second.send();
    EXPECT_EQ(loop.run_once(1000), 0);
    EXPECT_EQ(calls, 1);
}

// As when a CAN socket is reopened: the new one often gets the same number.
TEST(EventLoop, WaitingEventDoesNotReachAReusedDescriptorNumber) {
    CL_Event_Loop loop;
    std::array<ST_Pipe, 2> pipes;
    const ST_Pipe replacement;
    int old_calls = 0;
    int new_calls = 0;
    const auto replace_other = [&](std::size_t other) {
        ++old_calls;
        const int number = pipes[other].output.get();
        loop.remove(number);
        ASSERT_EQ(::dup2(replacement.output.get(), number), number);
        ASSERT_EQ(loop.add(number, [&] { ++new_calls; }), 0);
    };
    ASSERT_EQ(loop.add(pipes[0].output.get(), [&] { replace_other(1); }), 0);
    ASSERT_EQ(loop.add(pipes[1].output.get(), [&] { replace_other(0); }), 0);
    pipes[0].send();
    pipes[1].send();
    EXPECT_EQ(loop.run_once(1000), 0);
    EXPECT_EQ(old_calls, 1);
    EXPECT_EQ(new_calls, 0);
}

TEST(EventLoop, AddReportsErrors) {
    CL_Event_Loop loop;
    const ST_Pipe pipe;
    EXPECT_EQ(loop.add(-1, [] {}), EBADF);
    EXPECT_EQ(loop.add(pipe.output.get(), [] {}), 0);
    EXPECT_EQ(loop.add(pipe.output.get(), [] {}), EEXIST);
}

TEST(EventLoop, StopEndsRun) {
    CL_Event_Loop loop;
    const ST_Pipe pipe;
    ASSERT_EQ(loop.add(pipe.output.get(), [&] { loop.stop(); }), 0);
    pipe.send();
    EXPECT_EQ(loop.run(), 0);
}

TEST(EventLoop, TerminationSignalsEndRun) {
    for (const int signal_number : {SIGTERM, SIGINT}) {
        CL_Event_Loop loop;
        ASSERT_EQ(loop.stop_on_signals(), 0);
        ASSERT_EQ(::kill(::getpid(), signal_number), 0);
        EXPECT_EQ(loop.run(), 0);
    }
}

TEST(Timer, FiresOnceAfterTheDelay) {
    CL_Event_Loop loop;
    CL_Timer timer;
    ASSERT_TRUE(timer.is_valid());
    std::uint64_t expirations = 0;
    ASSERT_EQ(loop.add(timer.fd(), [&] { expirations += timer.acknowledge(); loop.stop(); }), 0);
    const std::uint64_t start = monotonic_now_ns();
    ASSERT_TRUE(timer.start_once(20 * NS_PER_MS));
    EXPECT_EQ(timer.acknowledge(), 0U);
    EXPECT_EQ(loop.run(), 0);
    EXPECT_GE(monotonic_now_ns() - start, 20 * NS_PER_MS);
    EXPECT_EQ(loop.run_once(50), 0);
    EXPECT_EQ(expirations, 1U);
}

TEST(Timer, ZeroDelayFiresAtOnce) {
    CL_Event_Loop loop;
    CL_Timer timer;
    std::uint64_t expirations = 0;
    ASSERT_EQ(loop.add(timer.fd(), [&] { expirations += timer.acknowledge(); }), 0);
    ASSERT_TRUE(timer.start_once(0));
    EXPECT_EQ(loop.run_once(1000), 0);
    EXPECT_EQ(expirations, 1U);
}

TEST(Timer, RepeatsUntilStopped) {
    CL_Event_Loop loop;
    CL_Timer timer;
    std::uint64_t expirations = 0;
    ASSERT_EQ(loop.add(timer.fd(), [&] { expirations += timer.acknowledge(); }), 0);
    ASSERT_TRUE(timer.start_periodic(5 * NS_PER_MS));
    while (expirations < 3U) {
        ASSERT_EQ(loop.run_once(1000), 0);
    }
    ASSERT_TRUE(timer.stop());
    const std::uint64_t at_stop = expirations;
    EXPECT_EQ(loop.run_once(30), 0);
    EXPECT_EQ(expirations, at_stop);
}

}  // namespace
