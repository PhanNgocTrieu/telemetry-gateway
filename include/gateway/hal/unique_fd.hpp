#ifndef TG_UNIQUE_FD_HPP
#define TG_UNIQUE_FD_HPP

namespace gateway::hal {

// Owns one file descriptor and closes it on destruction.
class CL_Unique_Fd final {
public:
    CL_Unique_Fd() noexcept = default;
    explicit CL_Unique_Fd(int fd) noexcept;
    ~CL_Unique_Fd() noexcept;

    CL_Unique_Fd(const CL_Unique_Fd&) = delete;
    CL_Unique_Fd& operator=(const CL_Unique_Fd&) = delete;
    CL_Unique_Fd(CL_Unique_Fd&& other) noexcept;
    CL_Unique_Fd& operator=(CL_Unique_Fd&& other) noexcept;

    int get() const noexcept;
    bool is_valid() const noexcept;

    // Closes the descriptor now.
    void reset() noexcept;

private:
    int fd_{-1};
};

}  // namespace gateway::hal

#endif  // TG_UNIQUE_FD_HPP
