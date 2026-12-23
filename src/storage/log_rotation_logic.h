#ifndef LOG_ROTATION_LOGIC_H
#define LOG_ROTATION_LOGIC_H

#include <stddef.h>
#include <stdint.h>

namespace LogRotationLogic {

struct FileStamp {
  uint64_t modified = 0;
  uint64_t tieBreaker = 0; // higher = newer when mtime resolution ties
  uint32_t tag = 0;        // caller-owned index (used by logger to map path)
  uint32_t bytes = 0;
  bool protectedFile = false;
  bool evict = false;
};

// Sort oldest first and return how many files must be removed so that after
// creating one new file both the count and total-byte quotas hold.
inline size_t selectEvictions(FileStamp* files, size_t count,
                              size_t maxFiles, uint64_t maxTotalBytes) {
  if (!files || count == 0) return 0;
  for (size_t i = 1; i < count; ++i) {
    FileStamp key = files[i];
    size_t j = i;
      while (j > 0 && (files[j - 1].modified > key.modified ||
                     (files[j - 1].modified == key.modified &&
                      files[j - 1].tieBreaker > key.tieBreaker))) {
      files[j] = files[j - 1];
      --j;
    }
    files[j] = key;
  }
  uint64_t total = 0;
  for (size_t i = 0; i < count; ++i) total += files[i].bytes;
  size_t remaining = count;
  size_t removed = 0;
  for (size_t i = 0; i < count; ++i) {
    if (remaining + 1 <= maxFiles && total <= maxTotalBytes) break;
    if (files[i].protectedFile) continue;
    files[i].evict = true;
    total -= files[i].bytes;
    --remaining;
    ++removed;
  }
  return removed;
}

} // namespace LogRotationLogic

#endif // LOG_ROTATION_LOGIC_H
