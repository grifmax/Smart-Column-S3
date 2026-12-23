#ifndef CONTROL_V2_SAMPLE_RATE_LOGIC_H
#define CONTROL_V2_SAMPLE_RATE_LOGIC_H

#include <stdint.h>

namespace ControlV2 {

// Rate estimate keyed by the sensor's own sample timestamp. Calling update()
// again between samples is intentionally a no-op: the previous estimate stays
// valid until the sensor produces a new value.
struct SampleRateStateV2 {
  bool initialized = false;
  bool hasRate = false;
  uint32_t lastSampleMs = 0;
  float lastValue = 0.0f;
  float ratePerMin = 0.0f;
};

inline bool updateSampleRate(SampleRateStateV2& state, bool valid,
                             uint32_t sampleMs, float value) {
  if (!valid) {
    state = SampleRateStateV2{};
    return false;
  }
  if (!state.initialized) {
    state.initialized = true;
    state.hasRate = false;
    state.lastSampleMs = sampleMs;
    state.lastValue = value;
    state.ratePerMin = 0.0f;
    return false;
  }
  if (sampleMs == state.lastSampleMs) return false;

  const uint32_t deltaMs = sampleMs - state.lastSampleMs;
  // A backwards clock jump (for example after reset) starts a new baseline.
  // Unsigned subtraction also handles the normal 32-bit millis() wrap.
  if (deltaMs == 0 || deltaMs >= 0x80000000UL) {
    state.lastSampleMs = sampleMs;
    state.lastValue = value;
    state.hasRate = false;
    state.ratePerMin = 0.0f;
    return false;
  }
  state.ratePerMin = (value - state.lastValue) * 60000.0f /
                     static_cast<float>(deltaMs);
  if (!(state.ratePerMin == state.ratePerMin) ||
      state.ratePerMin > 3.4e38f || state.ratePerMin < -3.4e38f) {
    state.ratePerMin = 0.0f;
    state.hasRate = false;
  } else {
    state.hasRate = true;
  }
  state.lastSampleMs = sampleMs;
  state.lastValue = value;
  return true;
}

} // namespace ControlV2

#endif // CONTROL_V2_SAMPLE_RATE_LOGIC_H
