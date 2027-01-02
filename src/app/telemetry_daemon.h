#ifndef TG_TELEMETRY_DAEMON_H
#define TG_TELEMETRY_DAEMON_H

#include "app/telemetry_pipeline.h"
#include "core/backoff.h"
#include "hal/can_socket.h"
#include "hal/event_loop.h"
#include "hal/timer.h"
#include "ipc/shm_segment.h"

#include <string>

namespace gateway::app {

struct ST_Telemetry_Options {
    std::string interface_name{};
    std::string shm_name{ipc::DEFAULT_SHM_NAME};
    bool is_verbose{false};  // Print the counters every second
};

// The telemetry process. It never exits because of CAN: if the interface is
// missing or fails, it keeps trying to open it.
class CL_Telemetry_Daemon final {
public:
    // The segment must be the writer's.
    CL_Telemetry_Daemon(ipc::CL_Shm_Segment segment, const ST_Telemetry_Options& options);
    ~CL_Telemetry_Daemon() noexcept = default;
    CL_Telemetry_Daemon(const CL_Telemetry_Daemon&) = delete;
    CL_Telemetry_Daemon& operator=(const CL_Telemetry_Daemon&) = delete;
    CL_Telemetry_Daemon(CL_Telemetry_Daemon&&) = delete;
    CL_Telemetry_Daemon& operator=(CL_Telemetry_Daemon&&) = delete;

    // Runs until SIGTERM or SIGINT. Returns 0 or an errno value.
    int run();

private:
    int start();
    void connect();
    void on_can_ready();
    void retry_later(int error);
    void print_status() const;

    ST_Telemetry_Options options_;
    ipc::CL_Shm_Segment segment_;
    hal::CL_Can_Socket socket_{};
    CL_Telemetry_Pipeline pipeline_;
    core::CL_Backoff backoff_;
    hal::CL_Event_Loop loop_{};
    hal::CL_Timer heartbeat_timer_{};
    hal::CL_Timer retry_timer_{};
    hal::CL_Timer status_timer_{};
    int reported_error_{0};  // So that each CAN problem is logged once
};

}  // namespace gateway::app

#endif  // TG_TELEMETRY_DAEMON_H
