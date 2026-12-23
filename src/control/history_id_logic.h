#ifndef HISTORY_ID_LOGIC_H
#define HISTORY_ID_LOGIC_H

#include <stdint.h>
#include <stdio.h>

namespace HistoryIdLogic {

// RTC time is used when it is plausible; otherwise the id carries a random
// per-boot token plus uptime, so it cannot collide with another boot's uptime.
inline void buildRunId(char* out, size_t outSize, uint32_t unixSeconds,
                       bool rtcValid, uint32_t uptimeSeconds,
                       uint32_t bootToken) {
  if (!out || outSize == 0) return;
  if (rtcValid && unixSeconds >= 1704067200UL) {
    snprintf(out, outSize, "%010lu", static_cast<unsigned long>(unixSeconds));
  } else {
    snprintf(out, outSize, "u%08lX_%010lu",
             static_cast<unsigned long>(bootToken),
             static_cast<unsigned long>(uptimeSeconds));
  }
}

} // namespace HistoryIdLogic

#endif // HISTORY_ID_LOGIC_H
