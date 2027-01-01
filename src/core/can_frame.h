#ifndef TG_CAN_FRAME_H
#define TG_CAN_FRAME_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace gateway::core {

constexpr std::size_t MAX_CAN_DATA = 8U;

// A classic CAN data or remote frame. hal/ converts from the Linux type.
struct ST_Can_Frame {
    std::uint32_t id{0U};
    bool is_extended{false};
    bool is_remote{false};
    std::uint8_t length{0U};
    std::array<std::uint8_t, MAX_CAN_DATA> data{};
};

}  // namespace gateway::core

#endif  // TG_CAN_FRAME_H
