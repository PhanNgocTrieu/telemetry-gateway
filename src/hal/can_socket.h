#ifndef TG_CAN_SOCKET_H
#define TG_CAN_SOCKET_H

#include "hal/can_source.h"
#include "hal/unique_fd.h"

#include <cstdint>
#include <string>

namespace gateway::hal {

// Reads the frames of README section 3 from a SocketCAN interface. The kernel
// filters out other IDs. Extended and remote frames with a matching ID still
// pass, so the decoder can count them.
class CL_Can_Socket final : public CL_Can_Source {
public:
    // Opens or reopens the socket. Returns 0 or an errno value, for example
    // ENODEV (no such interface) or ENETDOWN (interface is down).
    int open(const std::string& interface_name) noexcept;
    void close() noexcept;

    // For the event loop. -1 when closed.
    int fd() const noexcept;

    ST_Can_Event read() noexcept override;
    std::uint64_t dropped_count() const noexcept override;

private:
    CL_Unique_Fd fd_{};
    std::uint32_t last_drop_counter_{0U};  // Kernel value for the current socket
    std::uint64_t dropped_count_{0U};      // Total over all reopens
};

}  // namespace gateway::hal

#endif  // TG_CAN_SOCKET_H
