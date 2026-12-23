#include <unity.h>

#include <../../src/control/cooling_policy_logic.h>

using CoolingPolicyLogic::shouldKeepCooling;

void test_invalid_or_stale_cube_always_keeps_cooling() {
  TEST_ASSERT_TRUE(shouldKeepCooling(false, 20.0f));
  TEST_ASSERT_TRUE(shouldKeepCooling(false, -100.0f));
  TEST_ASSERT_TRUE(shouldKeepCooling(false, 95.0f));
}

void test_valid_hot_cube_keeps_cooling_at_and_above_threshold() {
  TEST_ASSERT_TRUE(shouldKeepCooling(true, 45.0f));
  TEST_ASSERT_TRUE(shouldKeepCooling(true, 45.01f));
  TEST_ASSERT_TRUE(shouldKeepCooling(true, 100.0f));
}

void test_only_valid_cube_below_forty_five_may_close_water() {
  TEST_ASSERT_FALSE(shouldKeepCooling(true, 44.99f));
  TEST_ASSERT_FALSE(shouldKeepCooling(true, 25.0f));
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_invalid_or_stale_cube_always_keeps_cooling);
  RUN_TEST(test_valid_hot_cube_keeps_cooling_at_and_above_threshold);
  RUN_TEST(test_only_valid_cube_below_forty_five_may_close_water);
  return UNITY_END();
}
