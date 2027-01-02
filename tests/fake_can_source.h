#ifndef TG_FAKE_CAN_SOURCE_H
#define TG_FAKE_CAN_SOURCE_H

#include "hal/can_source.h"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace gateway::test {

// Returns the given events, then Nothing. Reading does not allocate.
class CL_Fake_Can_Source final : public hal::CL_Can_Source {
public:
    void set_events(std::vector<hal::ST_Can_Event> events) {
        events_ = std::move(events);
        next_ = 0;
    }
    void set_dropped_count(std::uint64_t count) { dropped_count_ = count; }
    std::size_t remaining() const { return events_.size() - next_; }

    hal::ST_Can_Event read() noexcept override {
        return (next_ < events_.size()) ? events_[next_++] : hal::ST_Can_Event{};
    }
    std::uint64_t dropped_count() const noexcept override { return dropped_count_; }

private:
    std::vector<hal::ST_Can_Event> events_;
    std::size_t next_ = 0;
    std::uint64_t dropped_count_ = 0;
};

}  // namespace gateway::test

#endif  // TG_FAKE_CAN_SOURCE_H
