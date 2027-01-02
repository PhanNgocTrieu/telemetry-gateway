#ifndef TG_CAN_INTERFACE_TEST_H
#define TG_CAN_INTERFACE_TEST_H

#include <net/if.h>
#include <unistd.h>

#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

namespace gateway::test {

inline bool run_command(const std::string& command) {
    return std::system(command.c_str()) == 0;
}

// For tests that need a CAN interface. As root, each test creates and deletes
// its own. Otherwise vcan0 is used, and tests that change an interface are
// skipped. With TG_REQUIRE_ALL_TESTS set, as in CI, a skip is a failure.
class CL_Can_Interface_Test : public ::testing::Test {
protected:
    void SetUp() override {
        if (is_root()) {
            interface_name = OWN_INTERFACE;
            ASSERT_TRUE(run_command("ip link add " + interface_name + " type vcan"));
            ASSERT_TRUE(run_command("ip link set " + interface_name + " up"));
        } else if (::if_nametoindex(interface_name.c_str()) == 0U) {
            skip("no vcan0; see README section 12");
        }
    }

    void TearDown() override {
        if (is_root() && (::if_nametoindex(OWN_INTERFACE) != 0U)) {
            EXPECT_TRUE(run_command(std::string{"ip link delete "} + OWN_INTERFACE));
        }
    }

    static bool is_root() { return ::geteuid() == 0U; }

    static void skip(const std::string& reason) {
        if (std::getenv("TG_REQUIRE_ALL_TESTS") != nullptr) {
            FAIL() << reason;
        }
        GTEST_SKIP() << reason;
    }

    std::string interface_name = "vcan0";

private:
    static constexpr const char* OWN_INTERFACE = "tgtest0";
};

}  // namespace gateway::test

#endif  // TG_CAN_INTERFACE_TEST_H
