#ifndef TG_EVENT_LOOP_H
#define TG_EVENT_LOOP_H

#include "hal/unique_fd.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>

namespace gateway::hal {

// A single-threaded epoll loop. Functions that return int give 0 or an errno value.
class CL_Event_Loop final {
public:
    // Runs when the descriptor is readable or has an error. It must read the
    // descriptor without blocking; the error then shows up in that read.
    using Handler = std::function<void()>;

    CL_Event_Loop() noexcept;
    ~CL_Event_Loop() noexcept = default;
    CL_Event_Loop(const CL_Event_Loop&) = delete;
    CL_Event_Loop& operator=(const CL_Event_Loop&) = delete;
    CL_Event_Loop(CL_Event_Loop&&) = delete;
    CL_Event_Loop& operator=(CL_Event_Loop&&) = delete;

    // False if the system could not create the loop.
    bool is_valid() const noexcept;

    // Does not take ownership. Handlers may add and remove descriptors,
    // including their own. Remove a descriptor before closing it.
    int add(int fd, Handler handler);
    void remove(int fd) noexcept;

    // Makes SIGTERM and SIGINT stop the loop instead of killing the process.
    // Call before starting any thread.
    int stop_on_signals();

    // Runs until stop() or an error.
    int run();

    // Waits once, for at most timeout_ms (-1: no limit), and runs what is ready.
    int run_once(int timeout_ms);

    void stop() noexcept;

private:
    struct ST_Entry {
        int fd{-1};
        std::shared_ptr<const Handler> handler{};
    };

    CL_Unique_Fd epoll_fd_;
    CL_Unique_Fd signal_fd_{};
    // The key is never reused, unlike a descriptor number, so an event that
    // was already waiting for a removed descriptor cannot reach a new one.
    std::map<std::uint64_t, ST_Entry> entries_{};
    std::uint64_t next_key_{0U};
    bool is_stopped_{false};
};

}  // namespace gateway::hal

#endif  // TG_EVENT_LOOP_H
