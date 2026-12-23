#include <unity.h>

#include <../../src/control/product_route_logic.h>

using namespace ProductRouteLogic;

void test_repeated_heads_request_plans_no_valve_edges() {
  Active active;
  active.heads = true;
  const Plan plan = ProductRouteLogic::plan(active, Valve::HEADS);
  TEST_ASSERT_FALSE(plan.changed());
  TEST_ASSERT_EQUAL_UINT8(0, plan.closeCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::NONE),
                          static_cast<uint8_t>(plan.open));
}

void test_route_switch_closes_old_valve_before_opening_target() {
  Active active;
  active.heads = true;
  const Plan plan = ProductRouteLogic::plan(active, Valve::BODY);
  TEST_ASSERT_TRUE(plan.changed());
  TEST_ASSERT_EQUAL_UINT8(1, plan.closeCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::HEADS),
                          static_cast<uint8_t>(plan.close[0]));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::BODY),
                          static_cast<uint8_t>(plan.open));
}

void test_open_target_is_not_closed_when_stray_valve_is_also_open() {
  Active active;
  active.heads = true;
  active.tails = true;
  const Plan plan = ProductRouteLogic::plan(active, Valve::HEADS);
  TEST_ASSERT_TRUE(plan.changed());
  TEST_ASSERT_EQUAL_UINT8(1, plan.closeCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::TAILS),
                          static_cast<uint8_t>(plan.close[0]));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::NONE),
                          static_cast<uint8_t>(plan.open));
}

void test_none_and_closed_requests_only_touch_open_valves() {
  Active active;
  active.heads = true;
  active.body = true;
  Plan plan = ProductRouteLogic::plan(active, Valve::NONE);
  TEST_ASSERT_EQUAL_UINT8(2, plan.closeCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::HEADS),
                          static_cast<uint8_t>(plan.close[0]));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::BODY),
                          static_cast<uint8_t>(plan.close[1]));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::NONE),
                          static_cast<uint8_t>(plan.open));

  const Active closed;
  plan = ProductRouteLogic::plan(closed, Valve::NONE);
  TEST_ASSERT_FALSE(plan.changed());

  plan = ProductRouteLogic::plan(closed, Valve::TAILS);
  TEST_ASSERT_EQUAL_UINT8(0, plan.closeCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::TAILS),
                          static_cast<uint8_t>(plan.open));
}

void test_return_to_heads_after_body_is_a_real_but_single_switch() {
  Active active;
  active.body = true;
  Plan plan = ProductRouteLogic::plan(active, Valve::HEADS);
  TEST_ASSERT_EQUAL_UINT8(1, plan.closeCount);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::BODY),
                          static_cast<uint8_t>(plan.close[0]));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Valve::HEADS),
                          static_cast<uint8_t>(plan.open));
}

void setUp() {}

void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_repeated_heads_request_plans_no_valve_edges);
  RUN_TEST(test_route_switch_closes_old_valve_before_opening_target);
  RUN_TEST(test_open_target_is_not_closed_when_stray_valve_is_also_open);
  RUN_TEST(test_none_and_closed_requests_only_touch_open_valves);
  RUN_TEST(test_return_to_heads_after_body_is_a_real_but_single_switch);
  return UNITY_END();
}
