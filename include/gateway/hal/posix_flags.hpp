#ifndef TG_POSIX_FLAGS_HPP
#define TG_POSIX_FLAGS_HPP

#include <cstdint>
#include <initializer_list>

namespace gateway::hal {

// POSIX flags are signed, but MISRA Rule 7.0.4 wants unsigned operands for '|'.
constexpr int combine_flags(std::initializer_list<int> flags) noexcept {
    std::uint32_t combined = 0U;
    for (const int flag : flags) {
        combined |= static_cast<std::uint32_t>(flag);
    }
    return static_cast<int>(combined);
}

}  // namespace gateway::hal

#endif  // TG_POSIX_FLAGS_HPP
