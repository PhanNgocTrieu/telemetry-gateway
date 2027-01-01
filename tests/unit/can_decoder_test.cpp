#include "core/can_decoder.h"

#include "core/can_frame.h"
#include "core/crc8.h"
#include "core/signals.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include <gtest/gtest.h>

namespace {

using gateway::core::CL_Can_Decoder;
using gateway::core::CL_Crc8;
using gateway::core::E_Decode_Status;
using gateway::core::NS_PER_MS;
using gateway::core::ST_Can_Frame;

ST_Can_Frame make_frame(std::uint32_t id, std::initializer_list<std::uint8_t> bytes) {
    ST_Can_Frame frame;
    frame.id = id;
    frame.length = static_cast<std::uint8_t>(bytes.size());
    std::copy(bytes.begin(), bytes.end(), frame.data.begin());
    return frame;
}

ST_Can_Frame speed_frame(std::uint8_t counter, std::uint16_t raw = 10'000) {
    const auto low = static_cast<std::uint8_t>(raw & 0xFFU);
    const auto high = static_cast<std::uint8_t>(raw >> 8U);
    CL_Crc8 crc;
    crc.update(low);
    crc.update(high);
    crc.update(counter);
    return make_frame(0x100, {low, high, counter, crc.value()});
}

class CL_Can_Decoder_Test : public ::testing::Test {
protected:
    void expect_value(const ST_Can_Frame& frame, std::int64_t value_milli) {
        const auto result = decoder.decode(frame, now_ns);
        EXPECT_EQ(result.status, E_Decode_Status::Ok);
        EXPECT_EQ(result.signal_id, frame.id);
        EXPECT_EQ(result.value_milli, value_milli);
    }

    void expect_status(const ST_Can_Frame& frame, E_Decode_Status status) {
        EXPECT_EQ(decoder.decode(frame, now_ns).status, status);
    }

    CL_Can_Decoder decoder;
    std::uint64_t now_ns = 1'000 * NS_PER_MS;
};

TEST_F(CL_Can_Decoder_Test, DecodesTheReadmeVectors) {
    expect_value(make_frame(0x100, {0x10, 0x27, 0x00, 0x65}), 100'000);
    expect_value(make_frame(0x101, {0xE0, 0x2E}), 3'000'000);
    expect_value(make_frame(0x102, {0x41}), 25'000);
    expect_value(make_frame(0x102, {0x64}), 60'000);
    EXPECT_EQ(decoder.rejected_count(), 0U);
}

// docs/can.md, worked example.
TEST_F(CL_Can_Decoder_Test, DecodesTheGuideExample) {
    expect_value(make_frame(0x100, {0x10, 0x27, 0x00, 0x65}), 100'000);
    expect_value(make_frame(0x100, {0x10, 0x27, 0x01, 0x78}), 100'000);
    expect_value(make_frame(0x100, {0x10, 0x27, 0x02, 0x5F}), 100'000);
    expect_value(make_frame(0x100, {0x10, 0x27, 0x03, 0x42}), 100'000);
}

TEST_F(CL_Can_Decoder_Test, CountsEachReasonSeparately) {
    auto remote = make_frame(0x102, {0x41});
    remote.is_remote = true;
    expect_status(remote, E_Decode_Status::UnsupportedFrame);
    expect_status(make_frame(0x102, {}), E_Decode_Status::WrongLength);
    expect_status(make_frame(0x100, {0, 0, 0, 0}), E_Decode_Status::BadCrc);
    expect_status(speed_frame(16), E_Decode_Status::BadCounter);
    expect_status(speed_frame(1), E_Decode_Status::Ok);
    expect_status(speed_frame(1), E_Decode_Status::RepeatedCounter);
    expect_status(speed_frame(1), E_Decode_Status::RepeatedCounter);
    EXPECT_EQ(decoder.rejected_count(E_Decode_Status::UnsupportedFrame), 1U);
    EXPECT_EQ(decoder.rejected_count(E_Decode_Status::WrongLength), 1U);
    EXPECT_EQ(decoder.rejected_count(E_Decode_Status::BadCrc), 1U);
    EXPECT_EQ(decoder.rejected_count(E_Decode_Status::BadCounter), 1U);
    EXPECT_EQ(decoder.rejected_count(E_Decode_Status::RepeatedCounter), 2U);
    EXPECT_EQ(decoder.rejected_count(E_Decode_Status::Ok), 0U);
    EXPECT_EQ(decoder.rejected_count(), 6U);
}

TEST_F(CL_Can_Decoder_Test, DecodesTheFullRange) {
    expect_value(speed_frame(0, 0), 0);
    expect_value(speed_frame(1, 1), 10);
    expect_value(speed_frame(2, 0xFFFF), 655'350);
    expect_value(make_frame(0x101, {0x00, 0x00}), 0);
    expect_value(make_frame(0x101, {0x01, 0x00}), 250);
    expect_value(make_frame(0x101, {0xFF, 0xFF}), 16'383'750);
    expect_value(make_frame(0x102, {0x00}), -40'000);
    expect_value(make_frame(0x102, {0xFF}), 215'000);
}

TEST_F(CL_Can_Decoder_Test, IgnoresUnknownIdsWithoutCountingThem) {
    expect_status(make_frame(0x0FF, {0x41}), E_Decode_Status::UnknownId);
    expect_status(make_frame(0x103, {0x41}), E_Decode_Status::UnknownId);
    EXPECT_EQ(decoder.rejected_count(), 0U);
}

TEST_F(CL_Can_Decoder_Test, RejectsEveryWrongLength) {
    std::uint64_t rejected = 0;
    for (const auto& spec : gateway::core::SIGNALS) {
        for (std::uint8_t length = 0; length <= gateway::core::MAX_CAN_DATA; ++length) {
            if (length != spec.frame_length) {
                ST_Can_Frame frame;
                frame.id = spec.can_id;
                frame.length = length;
                expect_status(frame, E_Decode_Status::WrongLength);
                ++rejected;
            }
        }
    }
    EXPECT_EQ(decoder.rejected_count(), rejected);
}

TEST_F(CL_Can_Decoder_Test, RejectsExtendedAndRemoteFrames) {
    auto extended = make_frame(0x102, {0x41});
    extended.is_extended = true;
    auto remote = make_frame(0x102, {0x41});
    remote.is_remote = true;
    expect_status(extended, E_Decode_Status::UnsupportedFrame);
    expect_status(remote, E_Decode_Status::UnsupportedFrame);
    EXPECT_EQ(decoder.rejected_count(), 2U);
}

TEST_F(CL_Can_Decoder_Test, DetectsEverySingleBitError) {
    for (std::size_t byte = 0; byte < 4U; ++byte) {
        for (unsigned bit = 0; bit < 8U; ++bit) {
            auto frame = speed_frame(0);
            frame.data[byte] = static_cast<std::uint8_t>(frame.data[byte] ^ (1U << bit));
            expect_status(frame, E_Decode_Status::BadCrc);
        }
    }
    EXPECT_EQ(decoder.rejected_count(), 32U);
}

TEST_F(CL_Can_Decoder_Test, RejectsACounterAbove15) {
    expect_status(speed_frame(15), E_Decode_Status::Ok);
    expect_status(speed_frame(16), E_Decode_Status::BadCounter);
    expect_status(speed_frame(255), E_Decode_Status::BadCounter);
}

TEST_F(CL_Can_Decoder_Test, CounterWrapsWithoutLoss) {
    for (std::uint32_t i = 0; i < 40U; ++i) {
        expect_status(speed_frame(static_cast<std::uint8_t>(i % 16U)), E_Decode_Status::Ok);
    }
    EXPECT_EQ(decoder.lost_count(), 0U);
}

TEST_F(CL_Can_Decoder_Test, RejectsARepeatedCounterAndContinues) {
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    expect_status(speed_frame(3), E_Decode_Status::RepeatedCounter);
    expect_status(speed_frame(4), E_Decode_Status::Ok);
    EXPECT_EQ(decoder.rejected_count(), 1U);
    EXPECT_EQ(decoder.lost_count(), 0U);
}

TEST_F(CL_Can_Decoder_Test, CountsSkippedFrames) {
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    expect_status(speed_frame(6), E_Decode_Status::Ok);
    EXPECT_EQ(decoder.lost_count(), 2U);
    expect_status(speed_frame(1), E_Decode_Status::Ok);  // 7 to 15 and 0
    EXPECT_EQ(decoder.lost_count(), 12U);
}

TEST_F(CL_Can_Decoder_Test, ARejectedFrameDoesNotMoveTheCounter) {
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    auto corrupt = speed_frame(4);
    corrupt.data[0] ^= 1U;
    expect_status(corrupt, E_Decode_Status::BadCrc);
    expect_status(speed_frame(4), E_Decode_Status::Ok);
    EXPECT_EQ(decoder.lost_count(), 0U);
}

TEST_F(CL_Can_Decoder_Test, AcceptsAnyCounterOnlyAfterATimeout) {
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    now_ns += 100 * NS_PER_MS;
    expect_status(speed_frame(3), E_Decode_Status::RepeatedCounter);
    now_ns += 1;
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    now_ns += 101 * NS_PER_MS;
    expect_status(speed_frame(9), E_Decode_Status::Ok);
    EXPECT_EQ(decoder.lost_count(), 0U);
}

TEST_F(CL_Can_Decoder_Test, RejectedFramesDoNotExtendTheTimeout) {
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    now_ns += 60 * NS_PER_MS;
    expect_status(speed_frame(3), E_Decode_Status::RepeatedCounter);
    now_ns += 60 * NS_PER_MS;
    expect_status(speed_frame(3), E_Decode_Status::Ok);
}

TEST_F(CL_Can_Decoder_Test, AcceptsAnyCounterAfterWakeUp) {
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    decoder.restart_counter();
    expect_status(speed_frame(3), E_Decode_Status::Ok);
    decoder.restart_counter();
    expect_status(speed_frame(16), E_Decode_Status::BadCounter);
    expect_status(speed_frame(9), E_Decode_Status::Ok);
    EXPECT_EQ(decoder.lost_count(), 0U);
}

}  // namespace
