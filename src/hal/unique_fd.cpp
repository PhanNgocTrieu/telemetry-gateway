#include "gateway/hal/unique_fd.hpp"

#include <unistd.h>

#include <utility>

namespace gateway::hal {

CL_Unique_Fd::CL_Unique_Fd(int fd) noexcept : fd_{fd} {}

CL_Unique_Fd::~CL_Unique_Fd() noexcept {
    reset();
}

CL_Unique_Fd::CL_Unique_Fd(CL_Unique_Fd&& other) noexcept : fd_{std::exchange(other.fd_, -1)} {}

CL_Unique_Fd& CL_Unique_Fd::operator=(CL_Unique_Fd&& other) noexcept {
    if (this != &other) {
        reset();
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

int CL_Unique_Fd::get() const noexcept {
    return fd_;
}

bool CL_Unique_Fd::is_valid() const noexcept {
    return fd_ >= 0;
}

void CL_Unique_Fd::reset() noexcept {
    if (is_valid()) {
        // Never retry: Linux frees the descriptor even when close() fails.
        static_cast<void>(::close(fd_));
        fd_ = -1;
    }
}

}  // namespace gateway::hal
