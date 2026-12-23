#include "chaos/fault_injection.hpp"

#include <gtest/gtest.h>

#include <optional>

namespace sim_devices {
namespace fault_injection {
namespace {

// The call path looks faults up by std::to_string(function_id), so only the
// canonical decimal form can ever match a call.
TEST(FaultInjectionTest, ParseFunctionIdAcceptsCanonicalDecimal) {
    EXPECT_EQ(parse_function_id("1"), std::optional<uint32_t>(1U));
    EXPECT_EQ(parse_function_id("42"), std::optional<uint32_t>(42U));
    EXPECT_EQ(parse_function_id("4294967295"), std::optional<uint32_t>(4294967295U));
}

TEST(FaultInjectionTest, ParseFunctionIdRefusesNonCanonicalOrOutOfRange) {
    EXPECT_EQ(parse_function_id(""), std::nullopt);
    EXPECT_EQ(parse_function_id("0"), std::nullopt);
    EXPECT_EQ(parse_function_id("00"), std::nullopt);
    EXPECT_EQ(parse_function_id("01"), std::nullopt);
    EXPECT_EQ(parse_function_id("001"), std::nullopt);
    EXPECT_EQ(parse_function_id("+1"), std::nullopt);
    EXPECT_EQ(parse_function_id("-1"), std::nullopt);
    EXPECT_EQ(parse_function_id(" 1"), std::nullopt);
    EXPECT_EQ(parse_function_id("1a"), std::nullopt);
    EXPECT_EQ(parse_function_id("4294967296"), std::nullopt);
    EXPECT_EQ(parse_function_id("99999999999999999999"), std::nullopt);
}

}  // namespace
}  // namespace fault_injection
}  // namespace sim_devices
