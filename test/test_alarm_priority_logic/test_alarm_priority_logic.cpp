#include <unity.h>

#include <../../src/control/alarm_priority_logic.h>

using namespace AlarmPriorityLogic;

void test_secondary_sensor_failure_never_overwrites_primary_emergency() {
  TEST_ASSERT_FALSE(mayReplacePrimaryAlarm(true));
  TEST_ASSERT_TRUE(mayReplacePrimaryAlarm(false));
}

void test_latched_sensor_alarm_is_not_auto_cleared_outside_demo() {
  TEST_ASSERT_FALSE(autoClearLatchedSensorAlarm(false));
  TEST_ASSERT_TRUE(autoClearLatchedSensorAlarm(true));
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_secondary_sensor_failure_never_overwrites_primary_emergency);
  RUN_TEST(test_latched_sensor_alarm_is_not_auto_cleared_outside_demo);
  return UNITY_END();
}
