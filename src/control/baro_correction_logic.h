#ifndef BARO_CORRECTION_LOGIC_H
#define BARO_CORRECTION_LOGIC_H

namespace BaroCorrectionLogic {

inline float adjustedCubeTemp(float baseTempC, float atmosphereHpa,
                              bool enabled, float standardHpa,
                              float cPerHpa) {
  if (!enabled) return baseTempC;
  return baseTempC + (atmosphereHpa - standardHpa) * cPerHpa;
}

} // namespace BaroCorrectionLogic

#endif // BARO_CORRECTION_LOGIC_H
