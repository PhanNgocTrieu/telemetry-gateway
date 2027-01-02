#include "app/telemetry_daemon.h"

#include "core/signals.h"
#include "hal/monotonic_clock.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>

namespace gateway::app {

namespace {

constexpr std::uint64_t HEARTBEAT_PERIOD_NS = 100U * core::NS_PER_MS;
constexpr std::uint64_t STATUS_PERIOD_NS = 1000U * core::NS_PER_MS;
constexpr std::uint64_t FIRST_RETRY_NS = 100U * core::NS_PER_MS;
constexpr std::uint64_t MAXIMUM_RETRY_NS = 2000U * core::NS_PER_MS;

void log(const std::string& text) {
    std::cout << "can-telemetry-daemon: " << text << std::endl;
}

}  // namespace

CL_Telemetry_Daemon::CL_Telemetry_Daemon(ipc::CL_Shm_Segment segment,
                                         const ST_Telemetry_Options& options)
    : options_{options},
      segment_{std::move(segment)},
      pipeline_{socket_, *segment_.writable_layout()},
      backoff_{FIRST_RETRY_NS, MAXIMUM_RETRY_NS} {}

int CL_Telemetry_Daemon::run() {
    int error = start();
    if (error == 0) {
        connect();
        error = loop_.run();
    }
    print_status();
    return error;
}

int CL_Telemetry_Daemon::start() {
    if ((!loop_.is_valid()) || (!heartbeat_timer_.is_valid()) || (!retry_timer_.is_valid()) ||
        (!status_timer_.is_valid())) {
        return EMFILE;
    }
    int error = loop_.stop_on_signals();
    if (error == 0) {
        error = loop_.add(heartbeat_timer_.fd(), [this] {
            static_cast<void>(heartbeat_timer_.acknowledge());
            pipeline_.beat(hal::monotonic_now_ns());
        });
    }
    if (error == 0) {
        error = loop_.add(retry_timer_.fd(), [this] {
            static_cast<void>(retry_timer_.acknowledge());
            connect();
        });
    }
    if (error == 0) {
        error = loop_.add(status_timer_.fd(), [this] {
            static_cast<void>(status_timer_.acknowledge());
            print_status();
        });
    }
    if ((error == 0) && (!heartbeat_timer_.start_periodic(HEARTBEAT_PERIOD_NS))) {
        error = errno;
    }
    if ((error == 0) && options_.is_verbose && (!status_timer_.start_periodic(STATUS_PERIOD_NS))) {
        error = errno;
    }
    pipeline_.beat(hal::monotonic_now_ns());
    return error;
}

void CL_Telemetry_Daemon::connect() {
    int error = socket_.open(options_.interface_name);
    if (error == 0) {
        error = loop_.add(socket_.fd(), [this] { on_can_ready(); });
    }
    if (error == 0) {
        backoff_.reset();
        reported_error_ = 0;
        pipeline_.on_source_reopened();
        log("reading " + options_.interface_name);
    } else {
        retry_later(error);
    }
}

void CL_Telemetry_Daemon::on_can_ready() {
    const int error = pipeline_.process_available();
    if (error != 0) {
        loop_.remove(socket_.fd());
        retry_later(error);
    }
}

void CL_Telemetry_Daemon::retry_later(int error) {
    socket_.close();
    if (error != reported_error_) {
        reported_error_ = error;
        log(options_.interface_name + ": " + std::system_category().message(error) + ", retrying");
    }
    if (!retry_timer_.start_once(backoff_.next_delay_ns())) {
        // Without the timer, CAN would never come back.
        log("cannot start the retry timer");
        loop_.stop();
    }
}

void CL_Telemetry_Daemon::print_status() const {
    const ipc::ST_Shm_Header& header = segment_.layout()->header;
    log("published " + std::to_string(pipeline_.published_count()) + ", rejected " +
        std::to_string(header.rejected_count.load(std::memory_order_relaxed)) + ", lost " +
        std::to_string(header.lost_count.load(std::memory_order_relaxed)) + ", dropped " +
        std::to_string(header.dropped_count.load(std::memory_order_relaxed)));
}

}  // namespace gateway::app
