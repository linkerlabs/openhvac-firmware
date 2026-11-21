#include "framework/test_framework.h"
#include "modules/utils/openhvac_math.h"
#include <cmath>

using namespace esphome::openhvac_core::math;

TEST_CASE(openhvac_math_round_1dp) {
  // Typical positive sensor values
  CHECK_EQ(round_1dp(46.111f), 46.1f);
  CHECK_EQ(round_1dp(46.166f), 46.2f);
  CHECK_EQ(round_1dp(180.012f), 180.0f);
  CHECK_EQ(round_1dp(180.089f), 180.1f);

  // Exact boundary and negative numbers
  CHECK_EQ(round_1dp(0.0f), 0.0f);
  CHECK_EQ(round_1dp(-12.34f), -12.3f);
  CHECK_EQ(round_1dp(-12.38f), -12.4f);

  // NaN and Inf safety
  CHECK(std::isnan(round_1dp(NAN)));
  CHECK(std::isinf(round_1dp(INFINITY)));
  CHECK(std::isinf(round_1dp(-INFINITY)));
}

TEST_CASE(openhvac_math_round_2dp) {
  // Voltage measurements
  CHECK_EQ(round_2dp(3.2981f), 3.30f);
  CHECK_EQ(round_2dp(3.2941f), 3.29f);
  CHECK_EQ(round_2dp(0.001f), 0.0f);
  CHECK_EQ(round_2dp(0.006f), 0.01f);

  // Negative voltage / dip values
  CHECK_EQ(round_2dp(-0.156f), -0.16f);

  // NaN and Inf safety
  CHECK(std::isnan(round_2dp(NAN)));
  CHECK(std::isinf(round_2dp(INFINITY)));
}

TEST_CASE(openhvac_math_round_dp_general) {
  CHECK_EQ(round_dp(123.456f, 0), 123.0f);
  CHECK_EQ(round_dp(123.456f, 1), 123.5f);
  CHECK_EQ(round_dp(123.456f, 2), 123.46f);
  CHECK_EQ(round_dp(123.4567f, 3), 123.457f);

  // NaN safety
  CHECK(std::isnan(round_dp(NAN, 2)));
}
