#ifndef COOLING_POLICY_LOGIC_H
#define COOLING_POLICY_LOGIC_H

namespace CoolingPolicyLogic {

constexpr float kHotCubeThresholdC = 45.0f;

// Invalid/stale cube temperature is treated as hot: never close condenser
// cooling on a missing reading.
inline bool shouldKeepCooling(bool cubeValid, float cubeTempC) {
  return !cubeValid || cubeTempC >= kHotCubeThresholdC;
}

} // namespace CoolingPolicyLogic

#endif // COOLING_POLICY_LOGIC_H
