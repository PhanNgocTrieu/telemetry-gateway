#include "can_text.h"

#include <cstdint>

#include <gtest/gtest.h>

namespace {

using gateway::core::ST_Can_Frame;
using gateway::tools::CL_Frame_Display;
using gateway::tools::E_Show;
using gateway::tools::parse_show;
using gateway::tools::time_to_text;
using gateway::tools::to_text;
using gateway::tools::value_to_text;

TEST(CanText, WritesFramesLikeCanUtils) {
    ST_Can_Frame frame;
    frame.id = 0x100;
    frame.length = 4;
    frame.data = {0x10, 0x27, 0x00, 0x65};
    EXPECT_EQ(to_text(frame), "100#10270065");
    frame.id = 0x1F;
    frame.length = 0;
    EXPECT_EQ(to_text(frame), "01F#");
    frame.is_extended = true;
    EXPECT_EQ(to_text(frame), "0000001F#");
    frame.is_remote = true;
    EXPECT_EQ(to_text(frame), "0000001F#R");
}

TEST(CanText, WritesValues) {
    EXPECT_EQ(value_to_text(100'000), "100.00");
    EXPECT_EQ(value_to_text(10), "0.01");
    EXPECT_EQ(value_to_text(3'000'250), "3000.25");
    EXPECT_EQ(value_to_text(-40'000), "-40.00");
    EXPECT_EQ(value_to_text(-500), "-0.50");
    EXPECT_EQ(time_to_text(1020), "     1.020 s");
}

TEST(CanText, LimitsEachKindOfFrameSeparately) {
    ST_Can_Frame speed;
    speed.id = 0x100;
    ST_Can_Frame rpm;
    rpm.id = 0x101;
    CL_Frame_Display some{E_Show::Some};
    EXPECT_TRUE(some.should_show(speed, 0));
    EXPECT_TRUE(some.should_show(rpm, 0));
    EXPECT_FALSE(some.should_show(speed, 20));
    EXPECT_TRUE(some.should_show(speed, 500));
    EXPECT_FALSE(some.should_show(speed, 520));
    CL_Frame_Display all{E_Show::All};
    EXPECT_TRUE(all.should_show(speed, 0));
    EXPECT_TRUE(all.should_show(speed, 0));
    CL_Frame_Display none{E_Show::None};
    EXPECT_FALSE(none.should_show(speed, 0));
}

TEST(CanText, ParsesTheShowOption) {
    EXPECT_EQ(parse_show("none"), E_Show::None);
    EXPECT_EQ(parse_show("some"), E_Show::Some);
    EXPECT_EQ(parse_show("all"), E_Show::All);
    EXPECT_FALSE(parse_show("x").has_value());
}

}  // namespace
