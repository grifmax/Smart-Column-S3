#ifndef ALARM_PRIORITY_LOGIC_H
#define ALARM_PRIORITY_LOGIC_H

namespace AlarmPriorityLogic {

// A primary process emergency (overheat, flood, vapor breakthrough, etc.)
// must stay visible even if secondary sensor freshness fails during output stop.
inline bool mayReplacePrimaryAlarm(bool primaryEmergencyActive) {
  return !primaryEmergencyActive;
}

// Outside explicit demo mode a latched sensor alarm is cleared only by the
// operator acknowledge/reset command, never merely by entering IDLE.
inline bool autoClearLatchedSensorAlarm(bool demoMode) { return demoMode; }

} // namespace AlarmPriorityLogic

#endif // ALARM_PRIORITY_LOGIC_H
