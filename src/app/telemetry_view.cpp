#include "app/telemetry_view.h"

#include "ipc/shm_layout.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace gateway::app {

namespace {

constexpr std::uint64_t STALE_AFTER_NS = 1000U * core::NS_PER_MS;

// Enough to catch up, but bounded, so a fast writer cannot hold the reader.
constexpr std::size_t MAX_READS_PER_UPDATE = 4U * ipc::RING_CAPACITY;

}  // namespace

CL_Telemetry_View::CL_Telemetry_View(const std::string& shm_name) : shm_name_{shm_name} {}

void CL_Telemetry_View::update(std::uint64_t now_ns) {
    if (segment_.has_value()) {
        read_samples();
        check_heartbeat(now_ns);
    }
    if (state_ != E_Link_State::Live) {
        attach();
        check_heartbeat(now_ns);
    }
}

E_Link_State CL_Telemetry_View::state() const noexcept {
    return state_;
}

const std::optional<ipc::ST_Shm_Error>& CL_Telemetry_View::last_error() const noexcept {
    return last_error_;
}

std::uint64_t CL_Telemetry_View::heartbeat_age_ns() const noexcept {
    return heartbeat_age_ns_;
}

const std::optional<ipc::ST_Sample>& CL_Telemetry_View::latest(
    std::size_t signal_index) const noexcept {
    return latest_[signal_index];
}

std::uint64_t CL_Telemetry_View::received_count() const noexcept {
    return received_count_;
}

std::uint64_t CL_Telemetry_View::missed_count() const noexcept {
    return earlier_missed_count_ + (reader_.has_value() ? reader_->missed_count() : 0U);
}

std::uint64_t CL_Telemetry_View::rejected_count() const noexcept {
    return segment_.has_value()
               ? segment_->layout()->header.rejected_count.load(std::memory_order_relaxed)
               : 0U;
}

std::uint64_t CL_Telemetry_View::lost_count() const noexcept {
    return segment_.has_value()
               ? segment_->layout()->header.lost_count.load(std::memory_order_relaxed)
               : 0U;
}

std::uint64_t CL_Telemetry_View::dropped_count() const noexcept {
    return segment_.has_value()
               ? segment_->layout()->header.dropped_count.load(std::memory_order_relaxed)
               : 0U;
}

void CL_Telemetry_View::attach() {
    ipc::CL_Shm_Segment::Result result = ipc::CL_Shm_Segment::open(shm_name_);
    if (const auto* const error = std::get_if<ipc::ST_Shm_Error>(&result)) {
        last_error_ = *error;
        return;
    }
    last_error_.reset();

    ipc::CL_Shm_Segment& opened = std::get<ipc::CL_Shm_Segment>(result);
    const std::uint64_t generation =
        opened.layout()->header.generation.load(std::memory_order_relaxed);
    // The same generation means that the daemon is frozen or dead, not restarted.
    const bool is_new =
        (!segment_.has_value()) ||
        (segment_->layout()->header.generation.load(std::memory_order_relaxed) != generation);
    if (is_new) {
        earlier_missed_count_ = missed_count();
        reader_.reset();  // It points into the old segment
        segment_ = std::move(opened);
        static_cast<void>(reader_.emplace(*segment_->layout()));
    }
}

void CL_Telemetry_View::read_samples() {
    for (std::size_t i = 0U; i < MAX_READS_PER_UPDATE; ++i) {
        const std::optional<ipc::ST_Sample> sample = reader_->read_next();
        if (!sample.has_value()) {
            return;
        }
        ++received_count_;
        const auto* const spec = std::find_if(
            core::SIGNALS.cbegin(), core::SIGNALS.cend(),
            [&sample](const core::ST_Signal_Spec& item) { return item.can_id == sample->signal_id; });
        if (spec != core::SIGNALS.cend()) {
            latest_[static_cast<std::size_t>(std::distance(core::SIGNALS.cbegin(), spec))] = sample;
        }
    }
}

void CL_Telemetry_View::check_heartbeat(std::uint64_t now_ns) noexcept {
    if (segment_.has_value()) {
        const std::uint64_t heartbeat_ns =
            segment_->layout()->header.heartbeat_ns.load(std::memory_order_acquire);
        // The daemon may have written it after now_ns was taken.
        heartbeat_age_ns_ = (now_ns > heartbeat_ns) ? (now_ns - heartbeat_ns) : 0U;
        state_ = (heartbeat_age_ns_ > STALE_AFTER_NS) ? E_Link_State::Stale : E_Link_State::Live;
    }
}

}  // namespace gateway::app
