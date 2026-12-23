#ifndef NUMERIC_SATURATION_LOGIC_H
#define NUMERIC_SATURATION_LOGIC_H

#include <stdint.h>

namespace NumericSaturationLogic {

inline uint16_t toUint16Saturating(float value) {
  if (!(value > 0.0f)) return 0;
  if (value >= 65535.0f) return UINT16_MAX;
  return static_cast<uint16_t>(value);
}

inline int32_t toInt32Saturating(double value) {
  if (!(value > static_cast<double>(INT32_MIN))) return INT32_MIN;
  if (value >= static_cast<double>(INT32_MAX)) return INT32_MAX;
  return static_cast<int32_t>(value);
}

} // namespace NumericSaturationLogic

#endif // NUMERIC_SATURATION_LOGIC_H
