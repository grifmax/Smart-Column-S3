#include <unity.h>

#include <../../src/storage/log_rotation_logic.h>

using LogRotationLogic::FileStamp;
using LogRotationLogic::selectEvictions;

void test_oldest_mtime_is_evicted_before_newer_despite_uptime_name() {
  FileStamp files[3];
  files[0].modified = 900; files[0].tieBreaker = 900; files[0].bytes = 100;
  files[1].modified = 500; files[1].tieBreaker = 500; files[1].bytes = 100;
  files[2].modified = 700; files[2].tieBreaker = 700; files[2].bytes = 100;
  TEST_ASSERT_EQUAL_UINT32(1, selectEvictions(files, 3, 3, 100000));
  TEST_ASSERT_TRUE(files[0].evict);
  TEST_ASSERT_EQUAL_UINT32(500, files[0].modified);
  TEST_ASSERT_FALSE(files[1].evict);
  TEST_ASSERT_FALSE(files[2].evict);
}

void test_byte_budget_evicts_multiple_oldest_until_room_for_new_file() {
  FileStamp files[4];
  for (int i = 0; i < 4; ++i) {
    files[i].modified = 100 + i;
    files[i].tieBreaker = 100 + i;
    files[i].bytes = 600;
  }
  TEST_ASSERT_EQUAL_UINT32(2, selectEvictions(files, 4, 10, 1500));
  TEST_ASSERT_TRUE(files[0].evict);
  TEST_ASSERT_TRUE(files[1].evict);
  TEST_ASSERT_FALSE(files[2].evict);
  TEST_ASSERT_FALSE(files[3].evict);
}

void test_equal_mtime_uses_numeric_tie_breaker_not_lexicographic_string() {
  FileStamp files[2];
  files[0].modified = 100; files[0].tieBreaker = 1000; files[0].bytes = 10;
  files[1].modified = 100; files[1].tieBreaker = 999; files[1].bytes = 10;
  TEST_ASSERT_EQUAL_UINT32(1, selectEvictions(files, 2, 2, 1000));
  TEST_ASSERT_TRUE(files[0].evict);
  TEST_ASSERT_EQUAL_UINT32(999, files[0].tieBreaker);
  TEST_ASSERT_FALSE(files[1].evict);
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_oldest_mtime_is_evicted_before_newer_despite_uptime_name);
  RUN_TEST(test_byte_budget_evicts_multiple_oldest_until_room_for_new_file);
  RUN_TEST(test_equal_mtime_uses_numeric_tie_breaker_not_lexicographic_string);
  return UNITY_END();
}
