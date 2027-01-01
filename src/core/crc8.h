#ifndef TG_CRC8_H
#define TG_CRC8_H

#include <cstdint>

namespace gateway::core {

// CRC-8 SAE J1850, calculated one byte at a time.
class CL_Crc8 {
public:
    void update(std::uint8_t byte) noexcept;
    std::uint8_t value() const noexcept;

private:
    std::uint32_t remainder_{0xFFU};
};

}  // namespace gateway::core

#endif  // TG_CRC8_H
