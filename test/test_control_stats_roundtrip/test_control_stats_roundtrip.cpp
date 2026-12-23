#include <unity.h>

#include <../../src/control/control_stats_logic.h>
#include <../../src/control/numeric_saturation_logic.h>

using namespace ControlStatsLogic;
using namespace NumericSaturationLogic;

void test_pressure_average_survives_load_resave_without_dimming() {
  Stats original;
  original.pressureSamples = 120;
  original.pressureRateAbsSum = 240.0f;
  const float saved = pressureRateAvg(original);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, saved);
  Stats loaded;
  loaded.pressureSamples = 120;
  restorePressureRateAverage(loaded, saved);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, saved, pressureRateAvg(loaded));
  // Second load/resave cycle must remain stable too.
  Stats loadedAgain;
  loadedAgain.pressureSamples = 120;
  restorePressureRateAverage(loadedAgain, pressureRateAvg(loaded));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, saved, pressureRateAvg(loadedAgain));
}

void test_phase_volume_and_speed_saturate_instead_of_wrapping() {
  TEST_ASSERT_EQUAL_UINT16(65535, toUint16Saturating(70000.0f));
  TEST_ASSERT_EQUAL_UINT16(65535, toUint16Saturating(65535.0f));
  TEST_ASSERT_EQUAL_UINT16(65534, toUint16Saturating(65534.9f));
  TEST_ASSERT_EQUAL_UINT16(0, toUint16Saturating(-5.0f));
  TEST_ASSERT_EQUAL_UINT16(0, toUint16Saturating(0.0f / 0.0f));
  TEST_ASSERT_EQUAL_UINT16(65535, toUint16Saturating(1.0f / 0.0f));
}

void test_int32_steps_saturates_for_hardware_max_runtime() {
  TEST_ASSERT_EQUAL_INT32(INT32_MAX, toInt32Saturating(3.0e9));
  TEST_ASSERT_EQUAL_INT32(INT32_MIN, toInt32Saturating(-3.0e9));
  TEST_ASSERT_EQUAL_INT32(123456, toInt32Saturating(123456.9));
  TEST_ASSERT_EQUAL_INT32(INT32_MIN, toInt32Saturating(0.0 / 0.0));
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_pressure_average_survives_load_resave_without_dimming);
  RUN_TEST(test_phase_volume_and_speed_saturate_instead_of_wrapping);
  RUN_TEST(test_int32_steps_saturates_for_hardware_max_runtime);
  return UNITY_END();
}
