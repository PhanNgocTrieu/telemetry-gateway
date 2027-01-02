#ifndef TG_TELEMETRY_VIEW_H
#define TG_TELEMETRY_VIEW_H

#include "core/signals.h"
#include "ipc/broadcast_ring_reader.h"
#include "ipc/sample.h"
#include "ipc/shm_segment.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace gateway::app {

enum class E_Link_State : std::uint8_t {
    Waiting,  // No daemon found yet; see last_error
    Live,
    Stale  // The daemon stopped or is frozen: no heartbeat for over 1 s
};

// What a reader knows about the telemetry daemon. It attaches to the shared
// memory, and attaches again by itself after the daemon was restarted.
class CL_Telemetry_View final {
public:
    explicit CL_Telemetry_View(const std::string& shm_name);

    // Reads everything new. Call it regularly, for example every 100 ms.
    void update(std::uint64_t now_ns);

    E_Link_State state() const noexcept;
    // Why attaching failed. Empty if there was no failure.
    const std::optional<ipc::ST_Shm_Error>& last_error() const noexcept;
    // Time since the last heartbeat at the last update.
    std::uint64_t heartbeat_age_ns() const noexcept;

    // The newest sample of a signal, by its index in core::SIGNALS.
    const std::optional<ipc::ST_Sample>& latest(std::size_t signal_index) const noexcept;

    // Totals of this reader, also over daemon restarts.
    std::uint64_t received_count() const noexcept;
    std::uint64_t missed_count() const noexcept;

    // Counters of the current daemon. Zero while there is none.
    std::uint64_t rejected_count() const noexcept;
    std::uint64_t lost_count() const noexcept;
    std::uint64_t dropped_count() const noexcept;

private:
    void attach();
    void read_samples();
    void check_heartbeat(std::uint64_t now_ns) noexcept;

    std::string shm_name_;
    std::optional<ipc::CL_Shm_Segment> segment_{};
    std::optional<ipc::CL_Broadcast_Ring_Reader> reader_{};
    std::array<std::optional<ipc::ST_Sample>, core::SIGNALS.size()> latest_{};
    std::optional<ipc::ST_Shm_Error> last_error_{};
    E_Link_State state_{E_Link_State::Waiting};
    std::uint64_t heartbeat_age_ns_{0U};
    std::uint64_t received_count_{0U};
    std::uint64_t earlier_missed_count_{0U};  // From readers before a restart
};

}  // namespace gateway::app

#endif  // TG_TELEMETRY_VIEW_H
