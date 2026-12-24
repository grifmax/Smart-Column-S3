#include <unity.h>

#include <../../src/control/rect_progress_logic.h>
#include <../../src/control/rect_validation_logic.h>

using namespace RectProgressLogic;
using RectValidationLogic::isValidSrRatioConfig;

void test_sr_ratio_zero_negative_nan_rejected_only_for_sr_mode() {
  TEST_ASSERT_TRUE(isValidSrRatioConfig(false, 0.0f));
  TEST_ASSERT_TRUE(isValidSrRatioConfig(true, 1.0f));
  TEST_ASSERT_TRUE(isValidSrRatioConfig(true, 20.0f));
  TEST_ASSERT_FALSE(isValidSrRatioConfig(true, 0.0f));
  TEST_ASSERT_FALSE(isValidSrRatioConfig(true, -1.0f));
  TEST_ASSERT_FALSE(isValidSrRatioConfig(true, 0.0f / 0.0f));
  TEST_ASSERT_FALSE(isValidSrRatioConfig(true, 21.0f));
}

void test_heads_without_volume_progress_times_out_into_safe_pause() {
  HeadsProgressState state;
  constexpr uint32_t kTimeoutMs = 600000UL;
  for (uint32_t elapsed = 0, now = 1000; elapsed < kTimeoutMs; elapsed += 1000) {
    TEST_ASSERT_FALSE(updateHeadsProgress(state, 42.0f, 1000, kTimeoutMs));
    now += 1000;
  }
  TEST_ASSERT_TRUE(updateHeadsProgress(state, 42.0f, 1000, kTimeoutMs));
}

void test_any_real_heads_volume_growth_resets_no_progress_timer() {
  HeadsProgressState state;
  TEST_ASSERT_FALSE(updateHeadsProgress(state, 10.0f, 1000, 10000));
  for (int i = 0; i < 9; ++i) {
    TEST_ASSERT_FALSE(updateHeadsProgress(state, 10.0f, 1000, 10000));
  }
  TEST_ASSERT_FALSE(updateHeadsProgress(state, 10.11f, 1000, 10000));
  TEST_ASSERT_EQUAL_UINT32(0, state.activeMs);
  for (int i = 0; i < 9; ++i) {
    TEST_ASSERT_FALSE(updateHeadsProgress(state, 10.11f, 1000, 10000));
  }
  TEST_ASSERT_TRUE(updateHeadsProgress(state, 10.11f, 1000, 10000));
}

void test_operator_pause_gap_starts_fresh_window_and_noise_does_not_reset() {
  HeadsProgressState state;
  updateHeadsProgress(state, 50.0f, 1000, 10000);
  for (int i = 0; i < 7; ++i) updateHeadsProgress(state, 50.0f, 1000, 10000);
  TEST_ASSERT_FALSE(updateHeadsProgress(state, 50.0f, 30000, 10000));
  TEST_ASSERT_EQUAL_UINT32(0, state.activeMs);
  for (int i = 0; i < 9; ++i) {
    TEST_ASSERT_FALSE(updateHeadsProgress(state, 50.05f, 1000, 10000));
  }
  TEST_ASSERT_TRUE(updateHeadsProgress(state, 50.05f, 1000, 10000));
}

void test_single_tick_longer_than_timeout_saturates_without_underflow() {
  HeadsProgressState state;
  updateHeadsProgress(state, 50.0f, 1000, 5000);
  TEST_ASSERT_TRUE(updateHeadsProgress(state, 50.0f, 4000, 3000));
  TEST_ASSERT_EQUAL_UINT32(3000, state.activeMs);
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_sr_ratio_zero_negative_nan_rejected_only_for_sr_mode);
  RUN_TEST(test_heads_without_volume_progress_times_out_into_safe_pause);
  RUN_TEST(test_any_real_heads_volume_growth_resets_no_progress_timer);
  RUN_TEST(test_operator_pause_gap_starts_fresh_window_and_noise_does_not_reset);
  RUN_TEST(test_single_tick_longer_than_timeout_saturates_without_underflow);
  return UNITY_END();
}
