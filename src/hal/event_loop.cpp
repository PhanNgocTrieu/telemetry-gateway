#include "hal/event_loop.h"

#include "hal/posix_flags.h"

#include <signal.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace gateway::hal {

namespace {

constexpr std::size_t MAX_EVENTS = 16U;

}  // namespace

CL_Event_Loop::CL_Event_Loop() noexcept : epoll_fd_{::epoll_create1(EPOLL_CLOEXEC)} {}

bool CL_Event_Loop::is_valid() const noexcept {
    return epoll_fd_.is_valid();
}

int CL_Event_Loop::add(int fd, Handler handler) {
    const std::uint64_t key = next_key_;
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.u64 = key;  // NOLINT(cppcoreguidelines-pro-type-union-access): kernel type
    if (::epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, fd, &event) != 0) {
        return errno;
    }
    ++next_key_;
    entries_[key] = ST_Entry{fd, std::make_shared<const Handler>(std::move(handler))};
    return 0;
}

void CL_Event_Loop::remove(int fd) noexcept {
    const auto entry = std::find_if(entries_.cbegin(), entries_.cend(),
                                    [fd](const auto& item) { return item.second.fd == fd; });
    if (entry != entries_.cend()) {
        // Fails only if the descriptor is already closed, which also removed it.
        static_cast<void>(::epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, fd, nullptr));
        static_cast<void>(entries_.erase(entry));
    }
}

int CL_Event_Loop::stop_on_signals() {
    // MISRA deviation D4: signalfd needs a signal mask.
    sigset_t signals{};
    static_cast<void>(::sigemptyset(&signals));
    static_cast<void>(::sigaddset(&signals, SIGTERM));
    static_cast<void>(::sigaddset(&signals, SIGINT));
    const int mask_error = ::pthread_sigmask(SIG_BLOCK, &signals, nullptr);
    if (mask_error != 0) {
        return mask_error;
    }
    CL_Unique_Fd fd{::signalfd(-1, &signals, combine_flags({SFD_NONBLOCK, SFD_CLOEXEC}))};
    if (!fd.is_valid()) {
        return errno;
    }
    const int raw_fd = fd.get();
    const int add_error = add(raw_fd, [this, raw_fd] {
        signalfd_siginfo info{};
        if (::read(raw_fd, &info, sizeof(info)) > 0) {
            stop();
        }
    });
    if (add_error == 0) {
        signal_fd_ = std::move(fd);
    }
    return add_error;
}

int CL_Event_Loop::run() {
    int error = 0;
    while ((!is_stopped_) && (error == 0)) {
        error = run_once(-1);
    }
    return error;
}

int CL_Event_Loop::run_once(int timeout_ms) {
    std::array<epoll_event, MAX_EVENTS> events{};
    const int count =
        ::epoll_wait(epoll_fd_.get(), events.data(), static_cast<int>(events.size()), timeout_ms);
    if (count < 0) {
        return (errno == EINTR) ? 0 : errno;
    }
    for (std::size_t i = 0U; i < static_cast<std::size_t>(count); ++i) {
        const std::uint64_t key =
            events[i].data.u64;  // NOLINT(cppcoreguidelines-pro-type-union-access): kernel type
        // An earlier handler in this round may have removed this entry.
        const auto entry = entries_.find(key);
        if (entry != entries_.cend()) {
            // The copy keeps the handler alive if it removes itself.
            const std::shared_ptr<const Handler> handler = entry->second.handler;
            (*handler)();
        }
    }
    return 0;
}

void CL_Event_Loop::stop() noexcept {
    is_stopped_ = true;
}

}  // namespace gateway::hal
