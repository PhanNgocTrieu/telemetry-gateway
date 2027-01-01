#include "gateway/ipc/shm_segment.hpp"

#include "gateway/hal/posix_flags.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <string>
#include <utility>

namespace gateway::ipc {

namespace {

constexpr int OWNER_ONLY = hal::combine_flags({S_IRUSR, S_IWUSR});
constexpr int OWNER_AND_GROUP_READ = hal::combine_flags({S_IRUSR, S_IWUSR, S_IRGRP});

ST_Shm_Error system_error(int error) noexcept {
    return ST_Shm_Error{E_Shm_Error::SystemError, error, 0U};
}

// Reserves the memory now. With ftruncate, a full /dev/shm would only show up
// later, as SIGBUS. Returns 0 or an errno value.
int reserve_memory(int fd) noexcept {
    int result = EINTR;
    while (result == EINTR) {
        result = ::posix_fallocate(fd, 0, static_cast<off_t>(sizeof(ST_Shm_Layout)));
    }
    return result;
}

std::optional<std::uint64_t> random_generation() noexcept {
    std::uint64_t value = 0U;
    ssize_t count = -1;
    do {
        count = ::getrandom(&value, sizeof(value), 0U);
    } while ((count < 0) && (errno == EINTR));

    std::optional<std::uint64_t> result{};
    if (count == static_cast<ssize_t>(sizeof(value))) {
        result = value;
    }
    return result;
}

// Only reads the header, so the file must be at least that long.
std::optional<ST_Shm_Error> check_header(const ST_Shm_Header& header, std::size_t file_size) noexcept {
    std::optional<ST_Shm_Error> error{};
    // Pairs with the release store in create(): the other fields are visible after this.
    const std::uint64_t magic = header.magic.load(std::memory_order_acquire);
    const std::uint64_t version = header.version.load(std::memory_order_relaxed);
    if (magic == 0U) {
        error = ST_Shm_Error{E_Shm_Error::NotReady, 0, 0U};
    } else if (magic != SHM_MAGIC) {
        error = ST_Shm_Error{E_Shm_Error::BadMagic, 0, 0U};
    } else if (version != SHM_VERSION) {
        error = ST_Shm_Error{E_Shm_Error::VersionMismatch, 0, version};
    } else if ((file_size != sizeof(ST_Shm_Layout)) ||
               (header.slot_size.load(std::memory_order_relaxed) != sizeof(ST_Ring_Slot)) ||
               (header.capacity.load(std::memory_order_relaxed) != RING_CAPACITY)) {
        error = ST_Shm_Error{E_Shm_Error::SizeMismatch, 0, 0U};
    } else {
        // The segment is usable.
    }
    return error;
}

}  // namespace

CL_Shm_Segment::Result CL_Shm_Segment::create(const std::string& name) {
    // The lock file is never removed: unlinking it would let two writers each
    // lock a different file with the same name.
    const std::string lock_name = name + ".lock";
    hal::CL_Unique_Fd lock{::shm_open(lock_name.c_str(), hal::combine_flags({O_RDWR, O_CREAT}),
                                      static_cast<mode_t>(OWNER_ONLY))};
    if (!lock.is_valid()) {
        return system_error(errno);
    }
    if (::flock(lock.get(), hal::combine_flags({LOCK_EX, LOCK_NB})) != 0) {
        const int error = errno;
        if (error == EWOULDBLOCK) {
            return ST_Shm_Error{E_Shm_Error::AlreadyRunning, 0, 0U};
        }
        return system_error(error);
    }

    // We hold the lock, so an existing segment belongs to a writer that died.
    if ((::shm_unlink(name.c_str()) != 0) && (errno != ENOENT)) {
        return system_error(errno);
    }
    const hal::CL_Unique_Fd fd{::shm_open(name.c_str(), hal::combine_flags({O_RDWR, O_CREAT, O_EXCL}),
                                          static_cast<mode_t>(OWNER_AND_GROUP_READ))};
    if (!fd.is_valid()) {
        return system_error(errno);
    }

    // From here on, the destructor unlinks the name on every error path.
    CL_Shm_Segment segment{};
    segment.lock_ = std::move(lock);
    segment.owned_name_ = name;

    const int reserve_error = reserve_memory(fd.get());
    if (reserve_error != 0) {
        return system_error(reserve_error);
    }
    const std::optional<std::uint64_t> generation = random_generation();
    if (!generation.has_value()) {
        return system_error(errno);
    }
    void* const address = ::mmap(nullptr, sizeof(ST_Shm_Layout),
                                 hal::combine_flags({PROT_READ, PROT_WRITE}), MAP_SHARED, fd.get(), 0);
    if (address == MAP_FAILED) {
        return system_error(errno);
    }
    segment.address_ = address;

    // MISRA deviation D2: starts the lifetime of the atomics. mmap memory is page-aligned.
    ST_Shm_Layout* const layout = new (address) ST_Shm_Layout{};
    segment.layout_ = layout;
    segment.writable_layout_ = layout;

    ST_Shm_Header& header = layout->header;
    header.version.store(SHM_VERSION, std::memory_order_relaxed);
    header.slot_size.store(sizeof(ST_Ring_Slot), std::memory_order_relaxed);
    header.capacity.store(RING_CAPACITY, std::memory_order_relaxed);
    header.generation.store(generation.value(), std::memory_order_relaxed);
    header.magic.store(SHM_MAGIC, std::memory_order_release);
    return Result{std::move(segment)};
}

CL_Shm_Segment::Result CL_Shm_Segment::open(const std::string& name) {
    const hal::CL_Unique_Fd fd{::shm_open(name.c_str(), O_RDONLY, static_cast<mode_t>(0U))};
    if (!fd.is_valid()) {
        const int error = errno;
        if (error == ENOENT) {
            return ST_Shm_Error{E_Shm_Error::NotFound, 0, 0U};
        }
        return system_error(error);
    }

    struct stat info {};
    if (::fstat(fd.get(), &info) != 0) {
        return system_error(errno);
    }
    const std::size_t file_size = static_cast<std::size_t>(info.st_size);
    if (file_size == 0U) {
        return ST_Shm_Error{E_Shm_Error::NotReady, 0, 0U};
    }
    if (file_size < sizeof(ST_Shm_Header)) {
        return ST_Shm_Error{E_Shm_Error::SizeMismatch, 0, 0U};
    }

    // The mapping may extend past the end of a smaller file. That is safe
    // because check_header() rejects it before anything else is read.
    void* const address =
        ::mmap(nullptr, sizeof(ST_Shm_Layout), PROT_READ, MAP_SHARED, fd.get(), 0);
    if (address == MAP_FAILED) {
        return system_error(errno);
    }
    CL_Shm_Segment segment{};
    segment.address_ = address;
    // MISRA deviation D1: mmap returns void*. The memory is page-aligned.
    segment.layout_ = static_cast<const ST_Shm_Layout*>(address);

    const std::optional<ST_Shm_Error> error = check_header(segment.layout_->header, file_size);
    if (error.has_value()) {
        return error.value();
    }
    return Result{std::move(segment)};
}

CL_Shm_Segment::~CL_Shm_Segment() noexcept {
    release();
}

CL_Shm_Segment::CL_Shm_Segment(CL_Shm_Segment&& other) noexcept
    : address_{std::exchange(other.address_, nullptr)},
      layout_{std::exchange(other.layout_, nullptr)},
      writable_layout_{std::exchange(other.writable_layout_, nullptr)},
      owned_name_{std::move(other.owned_name_)},
      lock_{std::move(other.lock_)} {
    // A moved-from string is not guaranteed to be empty.
    other.owned_name_.clear();
}

CL_Shm_Segment& CL_Shm_Segment::operator=(CL_Shm_Segment&& other) noexcept {
    if (this != &other) {
        release();
        address_ = std::exchange(other.address_, nullptr);
        layout_ = std::exchange(other.layout_, nullptr);
        writable_layout_ = std::exchange(other.writable_layout_, nullptr);
        owned_name_ = std::move(other.owned_name_);
        other.owned_name_.clear();
        lock_ = std::move(other.lock_);
    }
    return *this;
}

const ST_Shm_Layout* CL_Shm_Segment::layout() const noexcept {
    return layout_;
}

ST_Shm_Layout* CL_Shm_Segment::writable_layout() noexcept {
    return writable_layout_;
}

void CL_Shm_Segment::release() noexcept {
    if (address_ != nullptr) {
        static_cast<void>(::munmap(address_, sizeof(ST_Shm_Layout)));
        address_ = nullptr;
        layout_ = nullptr;
        writable_layout_ = nullptr;
    }
    // Unlink before unlocking, or we could remove the next writer's segment.
    if (!owned_name_.empty()) {
        static_cast<void>(::shm_unlink(owned_name_.c_str()));
        owned_name_.clear();
    }
    lock_.reset();
}

}  // namespace gateway::ipc
