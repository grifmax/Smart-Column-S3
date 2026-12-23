#include <unity.h>

#include <../../src/control/v2/sample_rate_logic.h>

using ControlV2::SampleRateStateV2;
using ControlV2::updateSampleRate;

void test_constant_signal_over_many_loop_ticks_never_spikes() {
  SampleRateStateV2 state;
  TEST_ASSERT_FALSE(updateSampleRate(state, true, 1000, 78.0f));
  for (uint32_t sample = 1; sample <= 20; ++sample) {
    const uint32_t sampleMs = 1000 + sample * 1000;
    for (uint32_t tick = 0; tick < 200; ++tick) {
      const bool updated = updateSampleRate(state, true, sampleMs,
                                            78.0f + sample * 0.5f);
      if (tick == 0) {
        TEST_ASSERT_TRUE(updated);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, 30.0f, state.ratePerMin);
      } else {
        TEST_ASSERT_FALSE(updated);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, 30.0f, state.ratePerMin);
      }
    }
  }
}

void test_new_value_is_divided_by_actual_sample_interval() {
  SampleRateStateV2 state;
  updateSampleRate(state, true, 10000, 80.0f);
  TEST_ASSERT_TRUE(updateSampleRate(state, true, 12000, 80.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.0f, state.ratePerMin);
  // Another loop tick must keep 15 C/min, not recalculate over ~10 ms.
  TEST_ASSERT_FALSE(updateSampleRate(state, true, 12000, 80.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.0f, state.ratePerMin);
}

void test_invalid_sensor_clears_rate_and_reacquires_baseline() {
  SampleRateStateV2 state;
  updateSampleRate(state, true, 1000, 80.0f);
  updateSampleRate(state, true, 2000, 82.0f);
  TEST_ASSERT_TRUE(state.hasRate);
  TEST_ASSERT_FALSE(updateSampleRate(state, false, 3000, 99.0f));
  TEST_ASSERT_FALSE(state.initialized);
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.0f, state.ratePerMin);
  TEST_ASSERT_FALSE(updateSampleRate(state, true, 4000, 90.0f));
  TEST_ASSERT_FALSE(state.hasRate);
}

void test_millis_wrap_and_backward_clock_are_baselines_not_huge_rates() {
  SampleRateStateV2 state;
  const uint32_t nearWrap = 0xFFFFFF00UL;
  updateSampleRate(state, true, nearWrap, 10.0f);
  TEST_ASSERT_TRUE(updateSampleRate(state, true, 244, 10.25f));
  TEST_ASSERT_TRUE(state.ratePerMin > 0.0f);
  TEST_ASSERT_TRUE(state.ratePerMin < 1000.0f);
  TEST_ASSERT_FALSE(updateSampleRate(state, true, 100, 50.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.0f, state.ratePerMin);
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_constant_signal_over_many_loop_ticks_never_spikes);
  RUN_TEST(test_new_value_is_divided_by_actual_sample_interval);
  RUN_TEST(test_invalid_sensor_clears_rate_and_reacquires_baseline);
  RUN_TEST(test_millis_wrap_and_backward_clock_are_baselines_not_huge_rates);
  return UNITY_END();
}
