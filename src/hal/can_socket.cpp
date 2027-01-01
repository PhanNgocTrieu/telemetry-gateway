#include "hal/can_socket.h"

#include "core/signals.h"
#include "hal/monotonic_clock.h"
#include "hal/posix_flags.h"

#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace gateway::hal {

namespace {

constexpr std::size_t CONTROLLER_STATUS_BYTE = 1U;
constexpr can_err_mask_t ERROR_CLASSES = CAN_ERR_BUSOFF | CAN_ERR_RESTARTED | CAN_ERR_CRTL;

// Returns 0 or an errno value.
template <typename T_Value>
int set_option(int fd, int level, int option, const T_Value& value) noexcept {
    const int result =
        ::setsockopt(fd, level, option, &value, static_cast<socklen_t>(sizeof(value)));
    return (result == 0) ? 0 : errno;
}

int set_all_options(int fd) noexcept {
    std::array<can_filter, core::SIGNALS.size()> filters{};
    std::transform(core::SIGNALS.cbegin(), core::SIGNALS.cend(), filters.begin(),
                   [](const core::ST_Signal_Spec& spec) {
                       return can_filter{spec.can_id, CAN_SFF_MASK};
                   });
    int error = set_option(fd, SOL_CAN_RAW, CAN_RAW_FILTER, filters);
    if (error == 0) {
        error = set_option(fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, ERROR_CLASSES);
    }
    if (error == 0) {
        error = set_option(fd, SOL_SOCKET, SO_RXQ_OVFL, 1);
    }
    return error;
}

int bind_to(int fd, unsigned int interface_index) noexcept {
    sockaddr_can address{};
    address.can_family = AF_CAN;
    address.can_ifindex = static_cast<int>(interface_index);
    // MISRA deviation D3: bind() takes the generic address type.
    const auto* const generic =
        reinterpret_cast<const sockaddr*>(&address);  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
    if (::bind(fd, generic, static_cast<socklen_t>(sizeof(address))) != 0) {
        return errno;
    }

    // bind() succeeds on an interface that is down and reports it here.
    int pending_error = 0;
    socklen_t length = static_cast<socklen_t>(sizeof(pending_error));
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &pending_error, &length) != 0) {
        return errno;
    }
    return pending_error;
}

core::ST_Can_Frame to_core_frame(const can_frame& raw) noexcept {
    core::ST_Can_Frame frame{};
    frame.is_extended = (raw.can_id & CAN_EFF_FLAG) != 0U;
    frame.is_remote = (raw.can_id & CAN_RTR_FLAG) != 0U;
    frame.id = raw.can_id & (frame.is_extended ? CAN_EFF_MASK : CAN_SFF_MASK);
    frame.length = raw.len;  // NOLINT(cppcoreguidelines-pro-type-union-access): kernel type
    std::copy(std::cbegin(raw.data), std::cend(raw.data), frame.data.begin());
    return frame;
}

ST_Can_Event to_event(const can_frame& raw) noexcept {
    ST_Can_Event event{};
    event.timestamp_ns = monotonic_now_ns();
    if ((raw.can_id & CAN_ERR_FLAG) == 0U) {
        event.type = E_Can_Event::Frame;
        event.frame = to_core_frame(raw);
    } else if ((raw.can_id & CAN_ERR_BUSOFF) != 0U) {
        event.type = E_Can_Event::BusOff;
    } else if ((raw.can_id & CAN_ERR_RESTARTED) != 0U) {
        event.type = E_Can_Event::Restarted;
    } else {
        event.type = E_Can_Event::ControllerProblem;
        event.controller_status = raw.data[CONTROLLER_STATUS_BYTE];
    }
    return event;
}

// The kernel adds its drop counter to a message only once it is not zero.
std::uint32_t read_drop_counter(msghdr& message, std::uint32_t previous) noexcept {
    std::uint32_t counter = previous;
    for (cmsghdr* item = CMSG_FIRSTHDR(&message); item != nullptr;
         item = CMSG_NXTHDR(&message, item)) {
        if ((item->cmsg_level == SOL_SOCKET) && (item->cmsg_type == SO_RXQ_OVFL)) {
            // MISRA deviation D3: the counter arrives as raw bytes.
            auto* const bytes =
                reinterpret_cast<std::uint8_t*>(&counter);  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
            static_cast<void>(std::copy_n(CMSG_DATA(item), sizeof(counter), bytes));
        }
    }
    return counter;
}

}  // namespace

int CL_Can_Socket::open(const std::string& interface_name) noexcept {
    close();

    const unsigned int interface_index = ::if_nametoindex(interface_name.c_str());
    if (interface_index == 0U) {
        return errno;
    }
    CL_Unique_Fd fd{
        ::socket(PF_CAN, combine_flags({SOCK_RAW, SOCK_NONBLOCK, SOCK_CLOEXEC}), CAN_RAW)};
    if (!fd.is_valid()) {
        return errno;
    }
    int error = set_all_options(fd.get());
    if (error == 0) {
        error = bind_to(fd.get(), interface_index);
    }
    if (error == 0) {
        fd_ = std::move(fd);
    }
    return error;
}

void CL_Can_Socket::close() noexcept {
    fd_.reset();
    last_drop_counter_ = 0U;
}

int CL_Can_Socket::fd() const noexcept {
    return fd_.get();
}

ST_Can_Event CL_Can_Socket::read() noexcept {
    can_frame raw{};
    iovec buffer{&raw, sizeof(raw)};
    alignas(cmsghdr) std::array<std::uint8_t, CMSG_SPACE(sizeof(std::uint32_t))> control{};
    msghdr message{};
    message.msg_iov = &buffer;
    message.msg_iovlen = 1U;
    message.msg_control = control.data();
    message.msg_controllen = control.size();

    ssize_t count = -1;
    do {
        count = ::recvmsg(fd_.get(), &message, 0);
    } while ((count < 0) && (errno == EINTR));

    ST_Can_Event event{};
    if (count == static_cast<ssize_t>(sizeof(raw))) {
        const std::uint32_t counter = read_drop_counter(message, last_drop_counter_);
        // Unsigned subtraction stays correct when the kernel counter wraps.
        dropped_count_ += static_cast<std::uint64_t>(counter - last_drop_counter_);
        last_drop_counter_ = counter;
        event = to_event(raw);
    } else if (count >= 0) {
        event.type = E_Can_Event::Failed;
        event.system_error = EIO;
    } else if (errno == EAGAIN) {
        // Nothing is waiting.
    } else {
        event.type = E_Can_Event::Failed;
        event.system_error = errno;
    }
    return event;
}

std::uint64_t CL_Can_Socket::dropped_count() const noexcept {
    return dropped_count_;
}

}  // namespace gateway::hal
