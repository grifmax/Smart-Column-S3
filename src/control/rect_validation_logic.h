#ifndef RECT_VALIDATION_LOGIC_H
#define RECT_VALIDATION_LOGIC_H

namespace RectValidationLogic {

// SR_RATIO = 1 in RectRefluxMode. A zero/negative/NaN ratio would close the
// takeoff window forever, so it is not a valid automatic rectification setup.
inline bool isValidSrRatioConfig(bool srRatioMode, float srRatio) {
  return !srRatioMode || (srRatio > 0.0f && srRatio <= 20.0f);
}

} // namespace RectValidationLogic

#endif // RECT_VALIDATION_LOGIC_H
