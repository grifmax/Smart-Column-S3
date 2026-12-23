#include <unity.h>
#include <string.h>

#include <../../src/control/history_id_logic.h>

using namespace HistoryIdLogic;

void test_rtc_timestamp_is_numeric_unix_id() {
  char id[40] = "";
  buildRunId(id, sizeof(id), 1766000000UL, true, 500, 0x1234);
  TEST_ASSERT_EQUAL_STRING("1766000000", id);
}
void test_no_rtc_uses_random_boot_token_not_plain_uptime() {
  char first[40] = "";
  char second[40] = "";
  buildRunId(first, sizeof(first), 0, false, 1000, 0xA1B2C3D4UL);
  buildRunId(second, sizeof(second), 0, false, 1000, 0xDEADBEEFUL);
  TEST_ASSERT_EQUAL_STRING("uA1B2C3D4_0000001000", first);
  TEST_ASSERT_TRUE(strcmp(first, second) != 0);
  TEST_ASSERT_FALSE(strcmp(first, "1000") == 0);
}
void test_implausible_clock_is_not_treated_as_unix_time() {
  char id[40] = "";
  buildRunId(id, sizeof(id), 5, true, 5, 1);
  TEST_ASSERT_EQUAL_STRING("u00000001_0000000005", id);
}
void setUp() {}
void tearDown() {}
int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_rtc_timestamp_is_numeric_unix_id);
  RUN_TEST(test_no_rtc_uses_random_boot_token_not_plain_uptime);
  RUN_TEST(test_implausible_clock_is_not_treated_as_unix_time);
  return UNITY_END();
}
