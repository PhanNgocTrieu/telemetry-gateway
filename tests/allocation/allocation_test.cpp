// Replaces operator new to prove that handling a CAN frame does not allocate.
// This needs its own program, because the replacement affects everything in it.

#include "app/telemetry_pipeline.h"
#include "can_sim_scenario.h"
#include "core/signals.h"
#include "fake_can_source.h"
#include "hal/event_loop.h"
#include "hal/unique_fd.h"

#include <sys/eventfd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::uint64_t allocation_count = 0;

}  // namespace

void* operator new(std::size_t size) {
    ++allocation_count;
    void* const memory = std::malloc(size);
    if (memory == nullptr) {
        throw std::bad_alloc{};
    }
    return memory;
}
// Used by std::stable_sort, for example.
void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    ++allocation_count;
    return std::malloc(size);
}
void operator delete(void* memory) noexcept {
    std::free(memory);
}
void operator delete(void* memory, std::size_t /*size*/) noexcept {
    std::free(memory);
}

namespace {

TEST(Allocation, TheCounterWorks) {
    const std::uint64_t before = allocation_count;
    const auto value = std::make_unique<std::uint64_t>(1);
    EXPECT_EQ(allocation_count, before + 1U);
}

TEST(Allocation, HandlingFramesInTheEventLoopDoesNotAllocate) {
    std::vector<gateway::hal::ST_Can_Event> events;
    gateway::tools::CL_Can_Scenario scenario{gateway::tools::E_Scenario::Malformed};
    for (std::uint64_t ms = 0; ms < 5000U; ++ms) {
        for (const auto& frame : scenario.next_ms()) {
            gateway::hal::ST_Can_Event event;
            event.type = gateway::hal::E_Can_Event::Frame;
            event.frame = frame;
            event.timestamp_ns = ms * gateway::core::NS_PER_MS;
            events.push_back(event);
        }
    }
    gateway::test::CL_Fake_Can_Source source;
    source.set_events(events);
    const auto layout = std::make_unique<gateway::ipc::ST_Shm_Layout>();
    gateway::app::CL_Telemetry_Pipeline pipeline{source, *layout};

    // Always readable, so the loop calls the handler every time.
    const gateway::hal::CL_Unique_Fd ready{::eventfd(1, EFD_CLOEXEC)};
    gateway::hal::CL_Event_Loop loop;
    ASSERT_EQ(loop.add(ready.get(), [&] { static_cast<void>(pipeline.process_available()); }), 0);

    const std::uint64_t before = allocation_count;
    while (source.remaining() > 0U) {
        static_cast<void>(loop.run_once(0));
        pipeline.beat(1);
    }
    EXPECT_EQ(allocation_count, before);
    EXPECT_EQ(pipeline.published_count(), 510U);
}

}  // namespace
