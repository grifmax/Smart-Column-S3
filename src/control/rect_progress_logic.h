#ifndef RECT_PROGRESS_LOGIC_H
#define RECT_PROGRESS_LOGIC_H

#include <stdint.h>

namespace RectProgressLogic {

struct HeadsProgressState {
  bool initialized = false;
  float bestVolumeMl = 0.0f;
  uint32_t activeMs = 0;
};

constexpr float kProgressEpsilonMl = 0.1f;
// A gap longer than this is an operator/automatic pause or a scheduler stall
// rather than active collection time. Resume starts a fresh observation window.
constexpr uint32_t kMaxActiveTickGapMs = 5000UL;

inline bool updateHeadsProgress(HeadsProgressState& state, float collectedMl,
                                uint32_t deltaMs, uint32_t timeoutMs) {
  if (deltaMs == 0 || timeoutMs == 0) return false;
  if (deltaMs > kMaxActiveTickGapMs) {
    state.activeMs = 0;
    return false;
  }
  if (!state.initialized ||
      collectedMl > state.bestVolumeMl + kProgressEpsilonMl) {
    state.initialized = true;
    if (collectedMl > state.bestVolumeMl) state.bestVolumeMl = collectedMl;
    state.activeMs = 0;
    return false;
  }
  if (state.activeMs >= timeoutMs ||
      deltaMs >= timeoutMs - state.activeMs) {
    state.activeMs = timeoutMs;
    return true;
  }
  state.activeMs += deltaMs;
  return false;
}

} // namespace RectProgressLogic

#endif // RECT_PROGRESS_LOGIC_H
