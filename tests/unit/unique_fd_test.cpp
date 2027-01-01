#include "gateway/hal/unique_fd.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <type_traits>
#include <utility>

#include <gtest/gtest.h>

namespace {

using gateway::hal::CL_Unique_Fd;

static_assert(!std::is_copy_constructible_v<CL_Unique_Fd>);
static_assert(!std::is_copy_assignable_v<CL_Unique_Fd>);
static_assert(std::is_nothrow_move_constructible_v<CL_Unique_Fd>);
static_assert(std::is_nothrow_move_assignable_v<CL_Unique_Fd>);

int open_null() {
    return ::open("/dev/null", O_RDONLY | O_CLOEXEC);
}

bool is_open(int fd) {
    return ::fcntl(fd, F_GETFD) != -1;
}

TEST(UniqueFd, DefaultIsInvalid) {
    const CL_Unique_Fd fd;
    EXPECT_FALSE(fd.is_valid());
}

TEST(UniqueFd, ClosesOnDestruction) {
    const int raw = open_null();
    ASSERT_GE(raw, 0);
    {
        const CL_Unique_Fd fd{raw};
        EXPECT_TRUE(fd.is_valid());
        EXPECT_TRUE(is_open(raw));
    }
    EXPECT_FALSE(is_open(raw));
}

TEST(UniqueFd, ResetClosesOnce) {
    const int raw = open_null();
    CL_Unique_Fd fd{raw};
    fd.reset();
    EXPECT_FALSE(fd.is_valid());
    EXPECT_FALSE(is_open(raw));
    fd.reset();
    EXPECT_FALSE(fd.is_valid());
}

TEST(UniqueFd, MoveConstructionTransfersOwnership) {
    const int raw = open_null();
    CL_Unique_Fd source{raw};
    const CL_Unique_Fd target{std::move(source)};
    EXPECT_FALSE(source.is_valid());
    EXPECT_EQ(target.get(), raw);
    EXPECT_TRUE(is_open(raw));
}

TEST(UniqueFd, MoveAssignmentClosesTheOldDescriptor) {
    const int old_raw = open_null();
    const int new_raw = open_null();
    CL_Unique_Fd target{old_raw};
    CL_Unique_Fd source{new_raw};
    target = std::move(source);
    EXPECT_FALSE(is_open(old_raw));
    EXPECT_EQ(target.get(), new_raw);
    EXPECT_TRUE(is_open(new_raw));
    EXPECT_FALSE(source.is_valid());
}

}  // namespace
