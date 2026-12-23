#include <unity.h>

#include <../../src/control/baro_correction_logic.h>

using BaroCorrectionLogic::adjustedCubeTemp;

void test_disabled_barocorrection_returns_unshifted_threshold() {
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 97.5f,
      adjustedCubeTemp(97.5f, 900.0f, false, 1013.25f, 0.03f));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 99.0f,
      adjustedCubeTemp(99.0f, 1050.0f, false, 1013.25f, 0.03f));
}

void test_enabled_barocorrection_shifts_threshold_by_atmosphere() {
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 97.5f,
      adjustedCubeTemp(97.5f, 1013.25f, true, 1013.25f, 0.03f));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 97.5f - 113.25f * 0.03f,
      adjustedCubeTemp(97.5f, 900.0f, true, 1013.25f, 0.03f));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 97.5f + 36.75f * 0.03f,
      adjustedCubeTemp(97.5f, 1050.0f, true, 1013.25f, 0.03f));
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_disabled_barocorrection_returns_unshifted_threshold);
  RUN_TEST(test_enabled_barocorrection_shifts_threshold_by_atmosphere);
  return UNITY_END();
}
