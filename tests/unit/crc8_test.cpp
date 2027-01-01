#include "gateway/core/crc8.hpp"

#include <cstdint>
#include <initializer_list>

#include <gtest/gtest.h>

namespace {

std::uint8_t crc_of(std::initializer_list<std::uint8_t> bytes) {
    gateway::core::CL_Crc8 crc;
    for (const std::uint8_t byte : bytes) {
        crc.update(byte);
    }
    return crc.value();
}

// Published check value for CRC-8 SAE J1850: the ASCII text "123456789".
TEST(Crc8, MatchesPublishedCheckValue) {
    EXPECT_EQ(crc_of({0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39}), 0x4B);
}

// README section 3: cansend vcan0 100#10270065
TEST(Crc8, MatchesReadmeSpeedFrame) {
    EXPECT_EQ(crc_of({0x10, 0x27, 0x00}), 0x65);
}

}  // namespace
