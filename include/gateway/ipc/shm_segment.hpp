#ifndef TG_SHM_SEGMENT_HPP
#define TG_SHM_SEGMENT_HPP

#include "gateway/hal/unique_fd.hpp"
#include "gateway/ipc/shm_layout.hpp"

#include <cstdint>
#include <string>
#include <variant>

namespace gateway::ipc {

enum class E_Shm_Error : std::uint8_t {
    AlreadyRunning,   // Another writer holds the lock
    NotFound,         // No segment with this name; retry later
    NotReady,         // The writer is still initialising it; retry later
    BadMagic,         // Not a telemetry segment
    VersionMismatch,  // See found_version
    SizeMismatch,     // Same version, but a different size
    SystemError       // See system_error
};

struct ST_Shm_Error {
    E_Shm_Error code{E_Shm_Error::SystemError};
    int system_error{0};             // errno value, for SystemError
    std::uint64_t found_version{0U};  // For VersionMismatch
};

// Owns the shared memory mapping. The writer also owns the segment name and a
// lock, so only one writer can exist. Names look like "/telemetry".
class CL_Shm_Segment final {
public:
    using Result = std::variant<CL_Shm_Segment, ST_Shm_Error>;

    // Writer: replaces any segment left behind by a crashed writer.
    static Result create(const std::string& name);

    // Reader: maps an existing segment read-only.
    static Result open(const std::string& name);

    ~CL_Shm_Segment() noexcept;

    CL_Shm_Segment(const CL_Shm_Segment&) = delete;
    CL_Shm_Segment& operator=(const CL_Shm_Segment&) = delete;
    CL_Shm_Segment(CL_Shm_Segment&& other) noexcept;
    CL_Shm_Segment& operator=(CL_Shm_Segment&& other) noexcept;

    // Null only after the segment has been moved from.
    const ST_Shm_Layout* layout() const noexcept;

    // Null for readers.
    ST_Shm_Layout* writable_layout() noexcept;

private:
    CL_Shm_Segment() noexcept = default;
    void release() noexcept;

    void* address_{nullptr};
    const ST_Shm_Layout* layout_{nullptr};
    ST_Shm_Layout* writable_layout_{nullptr};
    std::string owned_name_{};  // Empty for readers
    hal::CL_Unique_Fd lock_{};  // Invalid for readers
};

}  // namespace gateway::ipc

#endif  // TG_SHM_SEGMENT_HPP
