#include "gateway/core/crc8.hpp"

#include <cstdint>

namespace gateway::core {

namespace {

constexpr std::uint32_t POLYNOMIAL = 0x1DU;
constexpr std::uint32_t FINAL_XOR = 0xFFU;
constexpr std::uint32_t TOP_BIT = 0x80U;
constexpr std::uint32_t BYTE_MASK = 0xFFU;
constexpr std::uint32_t BITS_PER_BYTE = 8U;

}  // namespace

void CL_Crc8::update(std::uint8_t byte) noexcept {
    remainder_ ^= static_cast<std::uint32_t>(byte);
    for (std::uint32_t bit = 0U; bit < BITS_PER_BYTE; ++bit) {
        const bool top_bit_set = (remainder_ & TOP_BIT) != 0U;
        remainder_ = (remainder_ << 1U) & BYTE_MASK;
        if (top_bit_set) {
            remainder_ ^= POLYNOMIAL;
        }
    }
}

std::uint8_t CL_Crc8::value() const noexcept {
    return static_cast<std::uint8_t>(remainder_ ^ FINAL_XOR);
}

}  // namespace gateway::core
