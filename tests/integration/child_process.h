#ifndef TG_CHILD_PROCESS_H
#define TG_CHILD_PROCESS_H

#include "hal/unique_fd.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace gateway::test {

// A program started by a test. It is killed if it still runs at the end.
class CL_Child_Process final {
public:
    explicit CL_Child_Process(std::vector<std::string> command) {
        std::vector<char*> pointers;
        for (auto& argument : command) {
            pointers.push_back(argument.data());
        }
        pointers.push_back(nullptr);
        std::array<int, 2> ends{};
        EXPECT_EQ(::pipe2(ends.data(), O_CLOEXEC), 0);
        output_ = hal::CL_Unique_Fd{ends[0]};
        const hal::CL_Unique_Fd input{ends[1]};
        pid_ = ::fork();
        EXPECT_GE(pid_, 0);
        if (pid_ == 0) {
            ::dup2(input.get(), STDOUT_FILENO);
            ::execv(pointers.front(), pointers.data());
            ::_exit(127);
        }
    }
    ~CL_Child_Process() {
        if (pid_ > 0) {
            send_signal(SIGKILL);
            wait();
        }
    }
    CL_Child_Process(const CL_Child_Process&) = delete;
    CL_Child_Process& operator=(const CL_Child_Process&) = delete;
    CL_Child_Process(CL_Child_Process&&) = delete;
    CL_Child_Process& operator=(CL_Child_Process&&) = delete;

    void send_signal(int signal_number) const { EXPECT_EQ(::kill(pid_, signal_number), 0); }

    // Returns the exit code, or minus the number of the signal that killed it.
    int wait() {
        int status = 0;
        EXPECT_EQ(::waitpid(pid_, &status, 0), pid_);
        pid_ = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
    }

    // Reads the standard output up to and including the text. False if the text
    // does not come within 15 seconds. Later calls continue from there.
    bool wait_for_output(const std::string& text) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
        std::string tail;
        while (std::chrono::steady_clock::now() < deadline) {
            const char next = next_character();
            if (next == '\0') {
                return false;
            }
            tail += next;
            if (tail.size() > text.size()) {
                tail.erase(0, 1);
            }
            if (tail == text) {
                return true;
            }
        }
        return false;
    }

    // Returns '\0' at the end of the output, or if nothing comes for 15 seconds.
    char next_character() const {
        pollfd item{output_.get(), POLLIN, 0};
        char next = '\0';
        const bool is_ready = ::poll(&item, 1, 15'000) == 1;
        return (is_ready && (::read(output_.get(), &next, 1) == 1)) ? next : '\0';
    }

private:
    hal::CL_Unique_Fd output_;
    pid_t pid_ = -1;
};

}  // namespace gateway::test

#endif  // TG_CHILD_PROCESS_H
