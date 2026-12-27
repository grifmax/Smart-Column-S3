/**
 * Smart-Column S3 - Logger
 */

#include "logger.h"
#include "log_rotation_logic.h"

#include "../fs_compat.h"
#include <ArduinoJson.h>
#include <cstring>
#include <stdlib.h>
#include <stdarg.h>
#include <time.h>
#include <algorithm>
#include <vector>

static File currentLogFile;
static char currentFilename[64] = "";
static uint32_t sessionStart = 0;
static uint32_t lastFlushMs = 0;

namespace {

constexpr size_t EVENT_BUFFER_SIZE = 128;
LogEvent recentEvents[EVENT_BUFFER_SIZE];
size_t recentEventCount = 0;
size_t recentEventWriteIndex = 0;
uint32_t nextEventSequence = 1;

struct ParsedPhaseTransitionEvent {
  bool matched = false;
  char mode[24] = "";
  char fromPhase[24] = "";
  char toPhase[24] = "";
  char reasonCode[40] = "";
  char operatorMessage[80] = "";
};

struct ParsedEquipmentTestEvent {
  bool matched = false;
  char tone[16] = "";
  char title[48] = "";
  char detail[96] = "";
};

struct ParsedServiceTestEvent {
  bool matched = false;
  char event[20] = "";
  char target[32] = "";
  char tone[16] = "";
  char detail[96] = "";
};

struct ParsedDosingEvent {
  bool matched = false;
  char event[20] = "";
  char route[16] = "";
  float requestedVolumeMl = 0.0f;
  float requestedRateMlH = 0.0f;
  float calibrationAtStart = 0.0f;
  float estimatedVolumeMl = 0.0f;
  uint32_t startedAtMs = 0;
  uint32_t finishedAtMs = 0;
  char finishReason[24] = "";
};

bool hasValidRtc(time_t now, const tm& timeinfo) {
  return now >= 1704067200 && timeinfo.tm_year >= (2024 - 1900);
}

void buildLogFilename(char* buffer, size_t bufferSize) {
  tm timeinfo = {};
  const time_t now = time(nullptr);
  const bool rtcReady =
      localtime_r(&now, &timeinfo) != nullptr && hasValidRtc(now, timeinfo);

  char baseName[56];
  if (rtcReady) {
    snprintf(baseName, sizeof(baseName), "%s%04d%02d%02d_%02d%02d%02d",
             LOG_FILE_PREFIX, timeinfo.tm_year + 1900, timeinfo.tm_mon + 1,
             timeinfo.tm_mday, timeinfo.tm_hour, timeinfo.tm_min,
             timeinfo.tm_sec);
  } else {
    snprintf(baseName, sizeof(baseName), "%ssession_%010lu", LOG_FILE_PREFIX,
             millis());
  }

  for (uint16_t suffix = 0; suffix < 1000; ++suffix) {
    if (suffix == 0) {
      snprintf(buffer, bufferSize, "%s%s", baseName, LOG_FILE_EXT);
    } else {
      snprintf(buffer, bufferSize, "%s_%03u%s", baseName, suffix,
               LOG_FILE_EXT);
    }

    if (!LittleFS.exists(buffer)) {
      return;
    }
  }

  snprintf(buffer, bufferSize, "%ssession_%010lu_fallback%s", LOG_FILE_PREFIX,
           millis(), LOG_FILE_EXT);
}

bool ensureLogDirectory() {
  // VFSImpl::mkdir is idempotent and returns true for an existing directory.
  // Do not call LittleFS.exists() first: LittleFSImpl::exists() calls
  // open(path, "r", false), which logs an E error for the missing directory.
  // Directory operations use "/logs"; file names use "/logs/...".
  if (LittleFS.mkdir(LOG_DIR_PATH)) return true;
  LOG_E("Logger: Failed to create log directory %s", LOG_DIR_PATH);
  return false;
}

void enforceRotation() {
  LOG_I("Logger: Checking for log rotation...");

  File root = LittleFS.open(LOG_DIR_PATH);
  if (!root || !root.isDirectory()) {
    return;
  }

  struct LogCandidate {
    String path;
    LogRotationLogic::FileStamp stamp;
  };
  std::vector<LogCandidate> candidates;
  File file = root.openNextFile();
  while (file) {
    String name = file.name();
    if (!file.isDirectory() && name.endsWith(LOG_FILE_EXT)) {
      LogCandidate candidate;
      candidate.path = name.startsWith(LOG_FILE_PREFIX)
                           ? name
                           : String(LOG_FILE_PREFIX) + name;
      candidate.stamp.modified = static_cast<uint64_t>(file.getLastWrite());
      candidate.stamp.bytes = static_cast<uint32_t>(file.size());
      candidate.stamp.tag = static_cast<uint32_t>(candidates.size());
      for (size_t i = 0; i < name.length(); ++i) {
        const char c = name.charAt(i);
        if (c >= '0' && c <= '9') {
          candidate.stamp.tieBreaker =
              candidate.stamp.tieBreaker * 10ULL + static_cast<uint64_t>(c - '0');
        }
      }
      candidates.push_back(candidate);
    }
    file = root.openNextFile();
  }
  root.close();

  std::vector<LogRotationLogic::FileStamp> stamps;
  stamps.reserve(candidates.size());
  for (const auto& candidate : candidates) stamps.push_back(candidate.stamp);
  const size_t evictions = LogRotationLogic::selectEvictions(
      stamps.data(), stamps.size(), LOG_MAX_FILES, LOG_MAX_TOTAL_BYTES);
  if (evictions > 0) {
    LOG_I("Logger: Rotation needed, deleting %u old files", static_cast<unsigned>(evictions));
    for (const auto& stamp : stamps) {
      if (!stamp.evict) continue;
      if (stamp.tag >= candidates.size()) continue;
      const String& path = candidates[stamp.tag].path;
      LOG_I("Logger: Deleting %s", path.c_str());
      if (!LittleFS.remove(path)) {
        LOG_W("Logger: Could not delete %s", path.c_str());
      }
    }
  }
}

const char* getLevelToken(uint8_t level) {
  switch (level) {
    case 1:
      return "warning";
    case 2:
      return "error";
    default:
      return "info";
  }
}

void copyToken(char* dest, size_t destSize, const char* start, size_t length) {
  if (!dest || destSize == 0) {
    return;
  }

  const size_t copyLength = min(length, destSize - 1);
  if (copyLength > 0) {
    memcpy(dest, start, copyLength);
  }
  dest[copyLength] = '\0';
}

bool parseNextTransitionField(const char*& cursor, char* key, size_t keySize,
                              char* value, size_t valueSize) {
  while (*cursor == ' ') {
    ++cursor;
  }
  if (*cursor == '\0') {
    return false;
  }

  const char* keyStart = cursor;
  while (*cursor != '\0' && *cursor != '=' && *cursor != ' ') {
    ++cursor;
  }
  if (*cursor != '=') {
    while (*cursor != '\0' && *cursor != ' ') {
      ++cursor;
    }
    return false;
  }

  copyToken(key, keySize, keyStart, static_cast<size_t>(cursor - keyStart));
  ++cursor;

  const char* valueStart = cursor;
  if (*cursor == '"') {
    ++valueStart;
    ++cursor;
    while (*cursor != '\0' && *cursor != '"') {
      ++cursor;
    }
    copyToken(value, valueSize, valueStart,
              static_cast<size_t>(cursor - valueStart));
    if (*cursor == '"') {
      ++cursor;
    }
    return true;
  }

  while (*cursor != '\0' && *cursor != ' ') {
    ++cursor;
  }
  copyToken(value, valueSize, valueStart, static_cast<size_t>(cursor - valueStart));
  return true;
}

ParsedPhaseTransitionEvent parsePhaseTransitionEvent(const char* message) {
  ParsedPhaseTransitionEvent parsed;
  if (!message) {
    return parsed;
  }

  constexpr const char* kPrefix = "phase_transition";
  constexpr size_t kPrefixLength = 16;
  if (strncmp(message, kPrefix, kPrefixLength) != 0) {
    return parsed;
  }

  parsed.matched = true;

  const char* cursor = message + kPrefixLength;
  char key[24] = "";
  char value[96] = "";

  while (*cursor != '\0') {
    key[0] = '\0';
    value[0] = '\0';
    if (!parseNextTransitionField(cursor, key, sizeof(key), value, sizeof(value))) {
      continue;
    }

    if (strcmp(key, "mode") == 0) {
      copyToken(parsed.mode, sizeof(parsed.mode), value, strlen(value));
    } else if (strcmp(key, "from") == 0) {
      copyToken(parsed.fromPhase, sizeof(parsed.fromPhase), value, strlen(value));
    } else if (strcmp(key, "to") == 0) {
      copyToken(parsed.toPhase, sizeof(parsed.toPhase), value, strlen(value));
    } else if (strcmp(key, "reason") == 0) {
      copyToken(parsed.reasonCode, sizeof(parsed.reasonCode), value, strlen(value));
    } else if (strcmp(key, "message") == 0) {
      copyToken(parsed.operatorMessage, sizeof(parsed.operatorMessage), value,
                strlen(value));
    }
  }

  return parsed;
}

ParsedEquipmentTestEvent parseEquipmentTestEvent(const char* message) {
  ParsedEquipmentTestEvent parsed;
  if (!message) {
    return parsed;
  }

  constexpr const char* kPrefix = "equipment_test";
  constexpr size_t kPrefixLength = 14;
  if (strncmp(message, kPrefix, kPrefixLength) != 0) {
    return parsed;
  }

  parsed.matched = true;

  const char* cursor = message + kPrefixLength;
  char key[24] = "";
  char value[128] = "";

  while (*cursor != '\0') {
    key[0] = '\0';
    value[0] = '\0';
    if (!parseNextTransitionField(cursor, key, sizeof(key), value,
                                  sizeof(value))) {
      continue;
    }

    if (strcmp(key, "tone") == 0) {
      copyToken(parsed.tone, sizeof(parsed.tone), value, strlen(value));
    } else if (strcmp(key, "title") == 0) {
      copyToken(parsed.title, sizeof(parsed.title), value, strlen(value));
    } else if (strcmp(key, "detail") == 0) {
      copyToken(parsed.detail, sizeof(parsed.detail), value, strlen(value));
    }
  }

  return parsed;
}

ParsedServiceTestEvent parseServiceTestEvent(const char* message) {
  ParsedServiceTestEvent parsed;
  if (!message) {
    return parsed;
  }

  constexpr const char* kPrefix = "service_test";
  constexpr size_t kPrefixLength = 12;
  if (strncmp(message, kPrefix, kPrefixLength) != 0) {
    return parsed;
  }

  parsed.matched = true;
  const char* cursor = message + kPrefixLength;
  char key[24] = "";
  char value[128] = "";
  while (*cursor != '\0') {
    key[0] = '\0';
    value[0] = '\0';
    if (!parseNextTransitionField(cursor, key, sizeof(key), value,
                                  sizeof(value))) {
      continue;
    }
    if (strcmp(key, "event") == 0) {
      copyToken(parsed.event, sizeof(parsed.event), value, strlen(value));
    } else if (strcmp(key, "target") == 0) {
      copyToken(parsed.target, sizeof(parsed.target), value, strlen(value));
    } else if (strcmp(key, "tone") == 0) {
      copyToken(parsed.tone, sizeof(parsed.tone), value, strlen(value));
    } else if (strcmp(key, "detail") == 0) {
      copyToken(parsed.detail, sizeof(parsed.detail), value, strlen(value));
    }
  }
  return parsed;
}

ParsedDosingEvent parseDosingEvent(const char* message) {
  ParsedDosingEvent parsed;
  if (!message) {
    return parsed;
  }

  constexpr const char* kPrefix = "dosing";
  constexpr size_t kPrefixLength = 6;
  if (strncmp(message, kPrefix, kPrefixLength) != 0) {
    return parsed;
  }

  parsed.matched = true;
  const char* cursor = message + kPrefixLength;
  char key[24] = "";
  char value[128] = "";
  while (*cursor != '\0') {
    key[0] = '\0';
    value[0] = '\0';
    if (!parseNextTransitionField(cursor, key, sizeof(key), value,
                                  sizeof(value))) {
      continue;
    }
    if (strcmp(key, "e") == 0) {
      copyToken(parsed.event, sizeof(parsed.event), value, strlen(value));
    } else if (strcmp(key, "r") == 0) {
      copyToken(parsed.route, sizeof(parsed.route), value, strlen(value));
    } else if (strcmp(key, "v") == 0) {
      parsed.requestedVolumeMl = strtof(value, nullptr);
    } else if (strcmp(key, "q") == 0) {
      parsed.requestedRateMlH = strtof(value, nullptr);
    } else if (strcmp(key, "c") == 0) {
      parsed.calibrationAtStart = strtof(value, nullptr);
    } else if (strcmp(key, "est") == 0 || strcmp(key, "a") == 0) {
      // "a" is retained for parsing logs written by older firmware.
      parsed.estimatedVolumeMl = strtof(value, nullptr);
    } else if (strcmp(key, "s") == 0) {
      parsed.startedAtMs = static_cast<uint32_t>(strtoul(value, nullptr, 10));
    } else if (strcmp(key, "f") == 0) {
      parsed.finishedAtMs = static_cast<uint32_t>(strtoul(value, nullptr, 10));
    } else if (strcmp(key, "x") == 0) {
      copyToken(parsed.finishReason, sizeof(parsed.finishReason), value,
                strlen(value));
    }
  }
  return parsed;
}

String escapeCsvField(const char* value) {
  String escaped = value ? String(value) : String();
  escaped.replace("\"", "\"\"");
  return escaped;
}

void pushRecentEvent(const LogEvent& rawEvent) {
  LogEvent event = rawEvent;
  if (event.timestamp == 0) {
    event.timestamp = millis();
  }
  event.sequence = nextEventSequence++;

  recentEvents[recentEventWriteIndex] = event;
  recentEventWriteIndex = (recentEventWriteIndex + 1) % EVENT_BUFFER_SIZE;
  if (recentEventCount < EVENT_BUFFER_SIZE) {
    recentEventCount++;
  }
}

const LogEvent* getEventAt(size_t orderedIndex) {
  if (orderedIndex >= recentEventCount) {
    return nullptr;
  }

  const size_t startIndex =
      (recentEventWriteIndex + EVENT_BUFFER_SIZE - recentEventCount) %
      EVENT_BUFFER_SIZE;
  const size_t actualIndex = (startIndex + orderedIndex) % EVENT_BUFFER_SIZE;
  return &recentEvents[actualIndex];
}

} // namespace

namespace Logger {

bool init() {
  LOG_I("Logger: Initializing...");

  if (!LittleFS.begin(true)) {
    LOG_E("Logger: LittleFS mount failed!");
    return false;
  }

  if (!ensureLogDirectory()) LOG_W("Logger: File logging unavailable");

  LOG_I("Logger: Ready");
  return true;
}

void startSession() {
  if (currentLogFile) {
    currentLogFile.close();
  }

  if (!ensureLogDirectory()) {
    LOG_E("Logger: Log directory unavailable; session not started");
    currentFilename[0] = '\0';
    return;
  }

  // Ротация перед созданием нового файла (Analysis Step 15)
  sessionStart = millis();
  lastFlushMs = sessionStart;
  currentFilename[0] = '\0';
  enforceRotation();

  buildLogFilename(currentFilename, sizeof(currentFilename));
  currentLogFile = LittleFS.open(currentFilename, FILE_WRITE);

  if (!currentLogFile) {
    LOG_E("Logger: Failed to open %s", currentFilename);
    currentFilename[0] = '\0';
    return;
  }

  if (currentLogFile.println("timestamp,t_cube,t_col_bot,t_col_top,t_reflux,t_tsa,"
                             "t_water_in,t_water_out,"
                             "p_cube,p_atm,abv,power,speed,volume,state,event") == 0) {
    LOG_E("Logger: Failed to write header to %s", currentFilename);
  }

  LOG_I("Logger: Session started -> %s", currentFilename);
}

void stopSession() {
  if (currentLogFile) {
    currentLogFile.flush();
    currentLogFile.close();
    LOG_I("Logger: Session stopped");
  }
}

bool isSessionActive() {
  return static_cast<bool>(currentLogFile);
}

void writeData(const SystemState& state) {
  if (!currentLogFile) {
    return;
  }

  char line[256];
  snprintf(line, sizeof(line),
           "%lu,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f,%.1f,%.1f,%.0f,%.1f,%."
           "1f,%d,",
           millis() - sessionStart, state.temps.cube, state.temps.columnBottom,
           state.temps.columnTop, state.temps.reflux, state.temps.tsa,
           state.temps.waterIn, state.temps.waterOut, state.pressure.cube,
           state.pressure.atmosphere, state.hydrometer.abv, state.power.power,
           state.pump.speedMlPerHour, state.pump.totalVolumeMl,
           static_cast<int>(state.rectPhase));

  if (currentLogFile.println(line) == 0) {
    LOG_W("Logger: Failed to write telemetry line");
    return;
  }

  if (millis() - lastFlushMs > 10000) {
    currentLogFile.flush();
    lastFlushMs = millis();
  }
}

void log(const LogEvent& event) {
  LOG_I("Event: %s", event.message);
  pushRecentEvent(event);

  if (currentLogFile) {
    char line[160];
    const uint32_t timestamp = sessionStart > 0 ? millis() - sessionStart : 0;
    snprintf(line, sizeof(line), "%lu,,,,,,,,,,,,,%d,%s", static_cast<unsigned long>(timestamp),
             event.level, event.message);
    if (currentLogFile.println(line) == 0) {
      LOG_W("Logger: Failed to write event line");
      return;
    }
    // Флеш на каждое событие — это запись во флеш-память прямо в
    // управляющем цикле. Копим и сбрасываем раз в секунду, аварии
    // (level >= 1) пишем сразу.
    if (event.level >= 1 || millis() - lastFlushMs >= 1000) {
        currentLogFile.flush();
        lastFlushMs = millis();
    }
  }
}

void logf(uint8_t level, const char* format, ...) {
  if (!format || !format[0]) {
    return;
  }

  LogEvent event{};
  event.timestamp = millis();
  event.level = level;

  va_list args;
  va_start(args, format);
  vsnprintf(event.message, sizeof(event.message), format, args);
  va_end(args);

  log(event);
}

String getLogsList() {
  String result = "[";
  File root = LittleFS.open(LOG_DIR_PATH);

  if (!root || !root.isDirectory()) {
    return "[]";
  }

  File file = root.openNextFile();
  bool first = true;

  while (file) {
    if (!file.isDirectory()) {
      if (!first) {
        result += ",";
      }
      result += "\"" + String(file.name()) + "\"";
      first = false;
    }
    file = root.openNextFile();
  }

  result += "]";
  return result;
}

String readLog(const char* filename) {
  File file = LittleFS.open(filename, FILE_READ);
  if (!file) {
    return "";
  }

  String content = file.readString();
  file.close();
  return content;
}

bool deleteLog(const char* filename) {
  if (LittleFS.remove(filename)) {
    LOG_I("Logger: Deleted %s", filename);
    return true;
  }

  LOG_E("Logger: Failed to delete %s", filename);
  return false;
}

const char* getCurrentLogFile() {
  return currentFilename[0] ? currentFilename : nullptr;
}

String getRecentEventsJson(uint16_t limit, uint32_t sinceSequence) {
  const size_t effectiveLimit =
      limit == 0 ? recentEventCount
                 : (recentEventCount < static_cast<size_t>(limit)
                        ? recentEventCount
                        : static_cast<size_t>(limit));
  size_t matchedCount = 0;

  for (size_t i = 0; i < recentEventCount; ++i) {
    const LogEvent* event = getEventAt(i);
    if (!event || event->sequence <= sinceSequence) {
      continue;
    }
    matchedCount++;
  }

  const size_t returnedCount =
      sinceSequence == 0 ? min(matchedCount, effectiveLimit) : matchedCount;
  
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  JsonArray events = root["events"].to<JsonArray>();

  const size_t skipCount =
      (sinceSequence == 0 && matchedCount > returnedCount)
          ? (matchedCount - returnedCount)
          : 0;
  size_t skipped = 0;
  uint32_t latestSequence = 0;

  for (size_t i = 0; i < recentEventCount; ++i) {
    const LogEvent* event = getEventAt(i);
    if (!event) {
      continue;
    }

    latestSequence = max(latestSequence, event->sequence);
    if (event->sequence <= sinceSequence) {
      continue;
    }
    if (skipped < skipCount) {
      skipped++;
      continue;
    }

    JsonObject item = events.add<JsonObject>();
    item["seq"] = event->sequence;
    item["timestamp"] = event->timestamp;
    item["level"] = event->level;
    item["levelStr"] = getLevelToken(event->level);
    item["message"] = event->message;

    const ParsedPhaseTransitionEvent parsed =
        parsePhaseTransitionEvent(event->message);
    const ParsedEquipmentTestEvent equipment =
        parseEquipmentTestEvent(event->message);
    const ParsedServiceTestEvent service = parseServiceTestEvent(event->message);
    const ParsedDosingEvent dosing = parseDosingEvent(event->message);
    item["kind"] = parsed.matched
                       ? "phase_transition"
                       : (service.matched ? "service_test"
                                          : (dosing.matched ? "dosing"
                                                           : (equipment.matched
                                                                  ? "equipment_test"
                                                                  : "log")));
    if (parsed.matched) {
      if (parsed.mode[0] != '\0') {
        item["mode"] = parsed.mode;
      }
      if (parsed.fromPhase[0] != '\0') {
        item["fromPhase"] = parsed.fromPhase;
      }
      if (parsed.toPhase[0] != '\0') {
        item["toPhase"] = parsed.toPhase;
      }
      if (parsed.reasonCode[0] != '\0') {
        item["reasonCode"] = parsed.reasonCode;
      }
      if (parsed.operatorMessage[0] != '\0') {
        item["operatorMessage"] = parsed.operatorMessage;
      }
    } else if (service.matched) {
      if (service.event[0] != '\0') {
        item["serviceEvent"] = service.event;
      }
      if (service.target[0] != '\0') {
        item["serviceTarget"] = service.target;
      }
      if (service.tone[0] != '\0') {
        item["tone"] = service.tone;
      }
      if (service.detail[0] != '\0') {
        item["detail"] = service.detail;
      }
    } else if (dosing.matched) {
      item["dosingEvent"] = dosing.event;
      item["dosingRoute"] = dosing.route;
      item["requestedVolumeMl"] = dosing.requestedVolumeMl;
      item["requestedRateMlH"] = dosing.requestedRateMlH;
      item["calibrationAtStart"] = dosing.calibrationAtStart;
      item["estimatedVolumeMl"] = dosing.estimatedVolumeMl;
      item["volumeBasis"] = "step_estimate";
      item["startedAt"] = dosing.startedAtMs;
      item["finishedAt"] = dosing.finishedAtMs;
      item["finishReason"] = dosing.finishReason;
    } else if (equipment.matched) {
      if (equipment.tone[0] != '\0') {
        item["tone"] = equipment.tone;
      }
      if (equipment.title[0] != '\0') {
        item["title"] = equipment.title;
      }
      if (equipment.detail[0] != '\0') {
        item["detail"] = equipment.detail;
      }
    }
  }

  root["count"] = events.size();
  root["nextSeq"] = latestSequence;

  String result;
  serializeJson(doc, result);
  return result;
}

String exportRecentEventsCsv(uint16_t limit) {
  String csv =
      "sequence,timestamp_ms,level,message,kind,mode,from_phase,to_phase,"
      "reason_code,operator_message,equipment_tone,equipment_title,"
      "equipment_detail,service_event,service_target,service_tone,service_detail,"
      "dosing_event,dosing_route,dosing_requested_volume_ml,"
      "dosing_requested_rate_ml_h,dosing_calibration_at_start,"
      "dosing_estimated_volume_ml,dosing_volume_basis,dosing_started_at_ms,dosing_finished_at_ms,"
      "dosing_finish_reason\n";
  const size_t effectiveLimit =
      limit == 0 ? recentEventCount
                 : (recentEventCount < static_cast<size_t>(limit)
                        ? recentEventCount
                        : static_cast<size_t>(limit));
  const size_t startIndex =
      recentEventCount > effectiveLimit ? (recentEventCount - effectiveLimit) : 0;

  for (size_t i = startIndex; i < recentEventCount; ++i) {
    const LogEvent* event = getEventAt(i);
    if (!event) {
      continue;
    }

    const ParsedPhaseTransitionEvent parsed =
        parsePhaseTransitionEvent(event->message);
    const ParsedEquipmentTestEvent equipment =
        parseEquipmentTestEvent(event->message);
    const ParsedServiceTestEvent service = parseServiceTestEvent(event->message);
    const ParsedDosingEvent dosing = parseDosingEvent(event->message);
    const String kind = parsed.matched
                            ? "phase_transition"
                            : (service.matched ? "service_test"
                                               : (dosing.matched ? "dosing"
                                                                : (equipment.matched
                                                                       ? "equipment_test"
                                                                       : "log")));
    const String mode = escapeCsvField(parsed.mode);
    const String fromPhase = escapeCsvField(parsed.fromPhase);
    const String toPhase = escapeCsvField(parsed.toPhase);
    const String reasonCode = escapeCsvField(parsed.reasonCode);
    const String operatorMessage = escapeCsvField(parsed.operatorMessage);
    const String equipmentTone = escapeCsvField(equipment.tone);
    const String equipmentTitle = escapeCsvField(equipment.title);
    const String equipmentDetail = escapeCsvField(equipment.detail);
    const String serviceEvent = escapeCsvField(service.event);
    const String serviceTarget = escapeCsvField(service.target);
    const String serviceTone = escapeCsvField(service.tone);
    const String serviceDetail = escapeCsvField(service.detail);
    const String dosingEvent = escapeCsvField(dosing.event);
    const String dosingRoute = escapeCsvField(dosing.route);
    const String dosingReason = escapeCsvField(dosing.finishReason);
    const String message = escapeCsvField(event->message);

    csv += String(event->sequence);
    csv += ",";
    csv += String(event->timestamp);
    csv += ",";
    csv += getLevelToken(event->level);
    csv += ",";
    csv += "\"";
    csv += message;
    csv += "\",";
    csv += kind;
    csv += ",\"";
    csv += mode;
    csv += "\",\"";
    csv += fromPhase;
    csv += "\",\"";
    csv += toPhase;
    csv += "\",\"";
    csv += reasonCode;
    csv += "\",\"";
    csv += operatorMessage;
    csv += "\",\"";
    csv += equipmentTone;
    csv += "\",\"";
    csv += equipmentTitle;
    csv += "\",\"";
    csv += equipmentDetail;
    csv += "\",\"";
    csv += serviceEvent;
    csv += "\",\"";
    csv += serviceTarget;
    csv += "\",\"";
    csv += serviceTone;
    csv += "\",\"";
    csv += serviceDetail;
    csv += "\",\"";
    csv += dosingEvent;
    csv += "\",\"";
    csv += dosingRoute;
    csv += "\",";
    csv += String(dosing.requestedVolumeMl, 1);
    csv += ",";
    csv += String(dosing.requestedRateMlH, 1);
    csv += ",";
    csv += String(dosing.calibrationAtStart, 3);
    csv += ",";
    csv += String(dosing.estimatedVolumeMl, 1);
    csv += ",\"step_estimate\",";
    csv += String(dosing.startedAtMs);
    csv += ",";
    csv += String(dosing.finishedAtMs);
    csv += ",\"";
    csv += dosingReason;
    csv += "\"\n";
  }

  return csv;
}

void clearRecentEvents() {
  recentEventCount = 0;
  recentEventWriteIndex = 0;
}

} // namespace Logger
