#include "hal/timer.h"

#include "hal/posix_flags.h"

#include <sys/timerfd.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>

namespace gateway::hal {

namespace {

constexpr std::uint64_t NS_PER_SECOND = 1'000'000'000U;

timespec to_timespec(std::uint64_t duration_ns) noexcept {
    timespec result{};
    result.tv_sec = static_cast<time_t>(duration_ns / NS_PER_SECOND);
    result.tv_nsec = static_cast<std::int64_t>(duration_ns % NS_PER_SECOND);
    return result;
}

}  // namespace

CL_Timer::CL_Timer() noexcept
    : fd_{::timerfd_create(CLOCK_MONOTONIC, combine_flags({TFD_NONBLOCK, TFD_CLOEXEC}))} {}

bool CL_Timer::is_valid() const noexcept {
    return fd_.is_valid();
}

int CL_Timer::fd() const noexcept {
    return fd_.get();
}

bool CL_Timer::start_once(std::uint64_t delay_ns) noexcept {
    return set(std::max<std::uint64_t>(delay_ns, 1U), 0U);
}

bool CL_Timer::start_periodic(std::uint64_t period_ns) noexcept {
    const std::uint64_t period = std::max<std::uint64_t>(period_ns, 1U);
    return set(period, period);
}

bool CL_Timer::stop() noexcept {
    return set(0U, 0U);
}

std::uint64_t CL_Timer::acknowledge() noexcept {
    std::uint64_t expirations = 0U;
    const ssize_t count = ::read(fd_.get(), &expirations, sizeof(expirations));
    return (count == static_cast<ssize_t>(sizeof(expirations))) ? expirations : 0U;
}

bool CL_Timer::set(std::uint64_t delay_ns, std::uint64_t period_ns) noexcept {
    itimerspec setting{};
    setting.it_value = to_timespec(delay_ns);
    setting.it_interval = to_timespec(period_ns);
    return ::timerfd_settime(fd_.get(), 0, &setting, nullptr) == 0;
}

}  // namespace gateway::hal
