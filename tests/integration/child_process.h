#ifndef TG_CHILD_PROCESS_H
#define TG_CHILD_PROCESS_H

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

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
        pid_ = ::fork();
        EXPECT_GE(pid_, 0);
        if (pid_ == 0) {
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

private:
    pid_t pid_ = -1;
};

}  // namespace gateway::test

#endif  // TG_CHILD_PROCESS_H
