#include "history.h"
#include "config.h"
#include "control/history_json_keys.h"
#include "control/history_id_logic.h"
#include "profiles.h"
#include <FS.h>
#include <esp_system.h>
#include <time.h>
#include <algorithm>

// Глобальный экземпляр рекордера
ProcessRecorder processRecorder;

// ============================================================================
// Сериализация агрегатов управления (1 Гц)
// ============================================================================

namespace {

float roundControlStat(float value) {
    // Aggregate control numbers do not need more than two decimals; rounding
    // keeps the per-phase blocks small in a 2 MB LittleFS history budget.
    return roundf(value * 100.0f) / 100.0f;
}

void writeControlStats(JsonObject obj, const ControlStatsLogic::Stats& stats) {
    obj["samples"] = stats.samples;
    obj["durationSec"] = stats.durationSec;
    obj["pausedSec"] = stats.pausedSec;
    obj["degradedSec"] = stats.degradedSec;
    obj["saturationSec"] = stats.saturationSec;
    obj["unpoweredSec"] = stats.unpoweredSec;
    obj["takeoffAllowedSec"] = stats.takeoffAllowedSec;
    obj["inBandSec"] = stats.inBandSec;
    obj["safetyTrips"] = stats.safetyTrips;

    obj["heaterReqAvgW"] =
        roundControlStat(ControlStatsLogic::heaterRequestedAvgW(stats));
    obj["heaterReqMaxW"] = roundControlStat(stats.heaterRequestedMaxW);
    obj["heaterAppliedAvgPct"] =
        roundControlStat(ControlStatsLogic::heaterAppliedAvgPercent(stats));
    obj["heaterAppliedMaxPct"] = roundControlStat(stats.heaterAppliedPercentMax);

    obj["powerAvgW"] = roundControlStat(ControlStatsLogic::powerAvgW(stats));
    obj["powerMaxW"] = roundControlStat(stats.powerMaxW);
    obj["energyWh"] = roundControlStat(stats.energyWh);

    obj["pumpAvgMlH"] = roundControlStat(ControlStatsLogic::pumpAvgMlH(stats));
    obj["pumpMaxMlH"] = roundControlStat(stats.pumpMaxMlH);

    obj["tempMinC"] = roundControlStat(stats.tempMinC);
    obj["tempAvgC"] = roundControlStat(ControlStatsLogic::tempAvgC(stats));
    obj["tempMaxC"] = roundControlStat(stats.tempMaxC);
    obj["overshootMaxC"] = roundControlStat(stats.overshootMaxC);

    obj["healthMin"] = roundControlStat(stats.healthMin);
    obj["healthAvg"] = roundControlStat(ControlStatsLogic::healthAvg(stats));
    obj["stabilityAvg"] =
        roundControlStat(ControlStatsLogic::stabilityAvg(stats));
    obj["floodRiskMax"] = roundControlStat(stats.floodRiskMax);
    obj["coolingMarginMin"] = roundControlStat(stats.coolingMarginMin);

    obj["pressureRateAvg"] =
        roundControlStat(ControlStatsLogic::pressureRateAvg(stats));
    obj["pressureRateMax"] = roundControlStat(stats.pressureRateAbsMax);
    obj["pressureMarginMin"] = roundControlStat(stats.pressureMarginMin);
}

void readControlStats(JsonObjectConst obj, ControlStatsLogic::Stats& stats) {
    if (obj.isNull()) {
        return;
    }

    stats.samples = obj["samples"] | 0;
    stats.durationSec = obj["durationSec"] | 0;
    stats.pausedSec = obj["pausedSec"] | 0;
    stats.degradedSec = obj["degradedSec"] | 0;
    stats.saturationSec = obj["saturationSec"] | 0;
    stats.unpoweredSec = obj["unpoweredSec"] | 0;
    stats.takeoffAllowedSec = obj["takeoffAllowedSec"] | 0;
    stats.inBandSec = obj["inBandSec"] | 0;
    stats.safetyTrips = obj["safetyTrips"] | 0;

    // Averages were flattened on write; restore them as sums so the derived
    // getters keep working after a reload.
    const float duration = static_cast<float>(stats.durationSec);
    stats.heaterRequestedSumW = (obj["heaterReqAvgW"] | 0.0f) * duration;
    stats.heaterRequestedMaxW = obj["heaterReqMaxW"] | 0.0f;
    stats.heaterAppliedPercentSum =
        (obj["heaterAppliedAvgPct"] | 0.0f) * duration;
    stats.heaterAppliedPercentMax = obj["heaterAppliedMaxPct"] | 0.0f;
    stats.powerSumW = (obj["powerAvgW"] | 0.0f) * duration;
    stats.powerMaxW = obj["powerMaxW"] | 0.0f;
    stats.energyWh = obj["energyWh"] | 0.0f;
    stats.pumpSumMlH = (obj["pumpAvgMlH"] | 0.0f) * duration;
    stats.pumpMaxMlH = obj["pumpMaxMlH"] | 0.0f;

    stats.tempMinC = obj["tempMinC"] | 0.0f;
    stats.tempMaxC = obj["tempMaxC"] | 0.0f;
    stats.tempSamples = stats.durationSec;
    stats.tempSumC =
        (obj["tempAvgC"] | 0.0f) * static_cast<float>(stats.tempSamples);
    stats.overshootMaxC = obj["overshootMaxC"] | 0.0f;

    stats.healthMin = obj["healthMin"] | 0.0f;
    stats.healthSamples = stats.durationSec;
    stats.healthSum =
        (obj["healthAvg"] | 0.0f) * static_cast<float>(stats.healthSamples);
    stats.stabilitySamples = stats.durationSec;
    stats.stabilitySum =
        (obj["stabilityAvg"] | 0.0f) * static_cast<float>(stats.stabilitySamples);
    stats.floodRiskMax = obj["floodRiskMax"] | 0.0f;
    stats.coolingMarginMin = obj["coolingMarginMin"] | 0.0f;
    stats.coolingSeen = HistoryJsonKeys::contains(obj, "coolingMarginMin");

    stats.pressureRateAbsMax = obj["pressureRateMax"] | 0.0f;
    stats.pressureMarginMin = obj["pressureMarginMin"] | 0.0f;
    stats.pressureSeen = HistoryJsonKeys::contains(obj, "pressureMarginMin");
    stats.pressureSamples = stats.durationSec;
    ControlStatsLogic::restorePressureRateAverage(
        stats, obj["pressureRateAvg"] | 0.0f);
}

} // namespace

// ============================================================================
// Инициализация системы истории
// ============================================================================

bool initHistory() {
    Serial.println("Инициализация системы истории процессов...");

    // Проверить, смонтирована ли LittleFS
    if (!LittleFS.begin(true)) {
        Serial.println("Ошибка: не удалось инициализировать LittleFS");
        return false;
    }

    // VFSImpl::mkdir returns true for an existing directory. Calling exists()
    // first would make LittleFSImpl open the missing path and log an E error
    // on the first boot with a clean filesystem.
    if (!LittleFS.mkdir(HISTORY_DIR)) {
        Serial.println("Ошибка: не удалось создать директорию /history");
        return false;
    }

    // Провести ротацию файлов (удалить лишние)
    rotateHistory();

    Serial.println("Система истории инициализирована");
    Serial.printf("Файлов в истории: %d\n", getHistoryCount());
    Serial.printf("Общий размер: %d байт\n", getHistorySize());

    return true;
}

// ============================================================================
// Сохранение процесса в историю
// ============================================================================

bool saveProcessHistory(const ProcessHistory& history) {
    String filename = String(HISTORY_DIR) + "/process_" + history.id + ".json";
    const String tempFilename = filename + ".tmp";
    const String backupFilename = filename + ".bak";

    Serial.printf("Сохранение процесса в историю: %s\n", filename.c_str());

    // Never truncate the last good run while serializing: write a complete
    // temporary file, then rotate the previous file to a backup and commit.
    File file = LittleFS.open(tempFilename, FILE_WRITE);
    if (!file) {
        Serial.println("Ошибка: не удалось создать временный файл истории");
        return false;
    }

    // Создать JSON документ
    JsonDocument doc;  // 32 КБ для полного процесса

    // Метаданные
    doc["id"] = history.id;
    doc["version"] = history.version;

    JsonObject metadata = doc["metadata"].to<JsonObject>();
    metadata["startTime"] = history.metadata.startTime;
    metadata["endTime"] = history.metadata.endTime;
    metadata["duration"] = history.metadata.duration;
    metadata["completedSuccessfully"] = history.metadata.completedSuccessfully;
    metadata["deviceId"] = history.metadata.deviceId;

    // Информация о процессе
    JsonObject process = doc["process"].to<JsonObject>();
    process["type"] = history.process.type;
    process["mode"] = history.process.mode;
    process["profileId"] = history.process.profileId;
    process["profile"] = history.process.profile;

    // Параметры
    JsonObject parameters = doc["parameters"].to<JsonObject>();
    parameters["targetPower"] = history.parameters.targetPower;
    parameters["headVolume"] = history.parameters.headVolume;
    parameters["bodyVolume"] = history.parameters.bodyVolume;
    parameters["tailVolume"] = history.parameters.tailVolume;
    parameters["pumpSpeedHead"] = history.parameters.pumpSpeedHead;
    parameters["pumpSpeedBody"] = history.parameters.pumpSpeedBody;
    parameters["stabilizationTime"] = history.parameters.stabilizationTime;
    parameters["wattControlEnabled"] = history.parameters.wattControlEnabled;
    parameters["smartDecrementEnabled"] = history.parameters.smartDecrementEnabled;

    // Метрики
    JsonObject metrics = doc["metrics"].to<JsonObject>();

    JsonObject temps = metrics["temperatures"].to<JsonObject>();
    JsonObject cube = temps["cube"].to<JsonObject>();
    cube["min"] = history.metrics.cube.min;
    cube["max"] = history.metrics.cube.max;
    cube["avg"] = history.metrics.cube.avg;
    cube["final"] = history.metrics.cube.final;

    JsonObject columnBottom = temps["columnBottom"].to<JsonObject>();
    columnBottom["min"] = history.metrics.columnBottom.min;
    columnBottom["max"] = history.metrics.columnBottom.max;
    columnBottom["avg"] = history.metrics.columnBottom.avg;
    columnBottom["final"] = history.metrics.columnBottom.final;

    JsonObject columnTop = temps["columnTop"].to<JsonObject>();
    columnTop["min"] = history.metrics.columnTop.min;
    columnTop["max"] = history.metrics.columnTop.max;
    columnTop["avg"] = history.metrics.columnTop.avg;
    columnTop["final"] = history.metrics.columnTop.final;

    JsonObject deflegmator = temps["deflegmator"].to<JsonObject>();
    deflegmator["min"] = history.metrics.deflegmator.min;
    deflegmator["max"] = history.metrics.deflegmator.max;
    deflegmator["avg"] = history.metrics.deflegmator.avg;
    deflegmator["final"] = history.metrics.deflegmator.final;

    JsonObject power = metrics["power"].to<JsonObject>();
    power["energyUsed"] = history.metrics.energyUsed;
    power["avgPower"] = history.metrics.avgPower;
    power["peakPower"] = history.metrics.peakPower;

    JsonObject pump = metrics["pump"].to<JsonObject>();
    pump["totalVolume"] = history.metrics.totalVolume;
    pump["avgSpeed"] = history.metrics.avgSpeed;

    JsonObject indicators = metrics["indicators"].to<JsonObject>();
    JsonObject processHealth = indicators["processHealth"].to<JsonObject>();
    processHealth["min"] = history.metrics.minProcessHealth;
    processHealth["avg"] = history.metrics.avgProcessHealth;
    indicators["stabilityIndexAvg"] = history.metrics.avgStabilityIndex;

    JsonObject coolingMargin = indicators["coolingMarginC"].to<JsonObject>();
    coolingMargin["min"] = history.metrics.minCoolingMarginC;
    coolingMargin["avg"] = history.metrics.avgCoolingMarginC;

    JsonObject floodRisk = indicators["floodRisk"].to<JsonObject>();
    floodRisk["max"] = history.metrics.maxFloodRisk;
    floodRisk["avg"] = history.metrics.avgFloodRisk;

    indicators["headsCompletionScoreFinal"] = history.metrics.lastHeadsCompletionScore;
    indicators["bodyEndScoreFinal"] = history.metrics.lastBodyEndScore;
    indicators["takeoffAllowedSamples"] = history.metrics.takeoffAllowedSamples;
    indicators["sensorFreshnessOkSamples"] = history.metrics.sensorFreshnessOkSamples;
    indicators["samples"] = history.metrics.indicatorSamples;

    // Фазы
    JsonArray phases = doc["phases"].to<JsonArray>();
    for (const auto& phase : history.phases) {
        JsonObject p = phases.add<JsonObject>();
        p["name"] = phase.name;
        p["startTime"] = phase.startTime;
        p["endTime"] = phase.endTime;
        p["duration"] = phase.duration;
        p["startTemp"] = phase.startTemp;
        p["endTemp"] = phase.endTemp;
        p["volume"] = phase.volume;
        p["avgSpeed"] = phase.avgSpeed;
        writeControlStats(p["control"].to<JsonObject>(), phase.control);
        if (!phase.reasonCode.isEmpty()) {
            p["reasonCode"] = phase.reasonCode;
        }
        if (!phase.operatorMessage.isEmpty()) {
            p["operatorMessage"] = phase.operatorMessage;
        }
    }

    // Временные ряды
    JsonObject timeseries = doc["timeseries"].to<JsonObject>();
    timeseries["interval"] = TIMESERIES_INTERVAL;
    JsonArray data = timeseries["data"].to<JsonArray>();

    // Ограничить количество точек для экономии памяти
    size_t step = 1;
    if (history.timeseries.size() > MAX_TIMESERIES_POINTS) {
        step = history.timeseries.size() / MAX_TIMESERIES_POINTS + 1;
    }

    for (size_t i = 0; i < history.timeseries.size(); i += step) {
        const auto& point = history.timeseries[i];
        JsonObject p = data.add<JsonObject>();
        p["time"] = point.time;
        p["cube"] = point.cube;
        p["columnTop"] = point.columnTop;
        p["columnBottom"] = point.columnBottom;
        p["deflegmator"] = point.deflegmator;
        p["power"] = point.power;
        p["voltage"] = point.voltage;
        p["current"] = point.current;
        p["pumpSpeed"] = point.pumpSpeed;
        p["processHealth"] = point.processHealth;
        p["stabilityIndex"] = point.stabilityIndex;
        p["floodRisk"] = point.floodRisk;
        p["coolingMarginC"] = point.coolingMarginC;
        p["headsCompletionScore"] = point.headsCompletionScore;
        p["bodyEndScore"] = point.bodyEndScore;
        p["takeoffAllowed"] = point.takeoffAllowed;
        p["sensorFreshnessOk"] = point.sensorFreshnessOk;
    }

    // Результаты
    JsonObject results = doc["results"].to<JsonObject>();
    results["headsCollected"] = history.results.headsCollected;
    results["bodyCollected"] = history.results.bodyCollected;
    results["tailsCollected"] = history.results.tailsCollected;
    results["totalCollected"] = history.results.totalCollected;
    results["status"] = history.results.status;

    JsonArray errors = results["errors"].to<JsonArray>();
    for (const auto& error : history.results.errors) {
        JsonObject e = errors.add<JsonObject>();
        e["time"] = error.time;
        e["message"] = error.message;
        e["severity"] = error.severity;
        if (!error.reasonCode.isEmpty()) {
            e["reasonCode"] = error.reasonCode;
        }
        if (!error.operatorMessage.isEmpty()) {
            e["operatorMessage"] = error.operatorMessage;
        }
    }

    JsonArray warnings = results["warnings"].to<JsonArray>();
    for (const auto& warning : history.results.warnings) {
        JsonObject w = warnings.add<JsonObject>();
        w["time"] = warning.time;
        w["message"] = warning.message;
        w["severity"] = warning.severity;
        if (!warning.reasonCode.isEmpty()) {
            w["reasonCode"] = warning.reasonCode;
        }
        if (!warning.operatorMessage.isEmpty()) {
            w["operatorMessage"] = warning.operatorMessage;
        }
    }

    if (!history.advisorSnapshot.schemaVersion.isEmpty() ||
        !history.advisorSnapshot.baselineProcessId.isEmpty() ||
        !history.advisorSnapshot.items.empty()) {
        JsonObject advisor = doc["advisorSnapshot"].to<JsonObject>();
        advisor["schemaVersion"] = history.advisorSnapshot.schemaVersion;
        advisor["createdAt"] = history.advisorSnapshot.createdAt;
        advisor["baselineProcessId"] = history.advisorSnapshot.baselineProcessId;
        advisor["baselineProfile"] = history.advisorSnapshot.baselineProfile;

        JsonArray advisorItems = advisor["items"].to<JsonArray>();
        for (const auto& item : history.advisorSnapshot.items) {
            JsonObject advisorItem = advisorItems.add<JsonObject>();
            advisorItem["kind"] = item.kind;
            advisorItem["code"] = item.code;
            advisorItem["tone"] = item.tone;
            advisorItem["title"] = item.title;
            advisorItem["detail"] = item.detail;
            advisorItem["action"] = item.action;
            if (!item.parameterKey.isEmpty()) {
                advisorItem["parameterKey"] = item.parameterKey;
            }
            if (item.previousValue != 0.0f) {
                advisorItem["previousValue"] = item.previousValue;
            }
            if (item.suggestedValue != 0.0f) {
                advisorItem["suggestedValue"] = item.suggestedValue;
            }
        }
    }

    // Заметки
    doc["notes"] = history.notes;

    // Агрегаты управления за весь прогон (1 Гц)
    writeControlStats(doc["controlStats"].to<JsonObject>(), history.controlStats);

    // Сериализовать в файл
    if (serializeJson(doc, file) == 0) {
        Serial.println("Ошибка: не удалось записать JSON");
        file.close();
        LittleFS.remove(tempFilename);
        return false;
    }

    file.flush();
    const size_t written = file.size();
    file.close();
    if (written == 0) {
        Serial.println("Ошибка: пустой временный файл истории");
        LittleFS.remove(tempFilename);
        return false;
    }

    if (LittleFS.exists(backupFilename)) LittleFS.remove(backupFilename);
    const bool hadOriginal = LittleFS.exists(filename);
    if (hadOriginal && !LittleFS.rename(filename, backupFilename)) {
        Serial.println("Ошибка: не удалось сохранить резервную копию истории");
        LittleFS.remove(tempFilename);
        return false;
    }
    if (!LittleFS.rename(tempFilename, filename)) {
        Serial.println("Ошибка: не удалось заменить файл истории");
        if (hadOriginal && LittleFS.exists(backupFilename)) {
            LittleFS.rename(backupFilename, filename);
        }
        LittleFS.remove(tempFilename);
        return false;
    }
    if (LittleFS.exists(backupFilename)) LittleFS.remove(backupFilename);

    Serial.printf("Процесс сохранён (%u байт)\n", static_cast<unsigned>(written));

    // Провести ротацию
    rotateHistory(history.id);

    return true;
}

// ============================================================================
// Загрузка процесса из истории
// ============================================================================

bool loadProcessHistory(const String& id, ProcessHistory& history) {
    String filename = String(HISTORY_DIR) + "/process_" + id + ".json";
    const String backupFilename = filename + ".bak";
    String sourceFilename = filename;
    bool recoveredFromBackup = false;

    if (!LittleFS.exists(filename)) {
        if (LittleFS.exists(backupFilename)) {
            sourceFilename = backupFilename;
            recoveredFromBackup = true;
            Serial.printf("История: основной файл отсутствует, читаю backup %s\n",
                          backupFilename.c_str());
        } else {
            Serial.printf("Ошибка: файл не найден: %s\n", filename.c_str());
            return false;
        }
    }

    File file = LittleFS.open(sourceFilename, FILE_READ);
    if (!file) {
        Serial.println("Ошибка: не удалось открыть файл");
        return false;
    }

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, file);
    file.close();

    if (error && !recoveredFromBackup && LittleFS.exists(backupFilename)) {
        Serial.printf("История: основной JSON повреждён (%s), пробую backup\n",
                      error.c_str());
        File backup = LittleFS.open(backupFilename, FILE_READ);
        if (backup) {
            error = deserializeJson(doc, backup);
            backup.close();
            if (!error) recoveredFromBackup = true;
        }
    }
    if (error) {
        Serial.printf("Ошибка парсинга JSON: %s\n", error.c_str());
        return false;
    }
    if (recoveredFromBackup) {
        // JSON is proven valid; restore the canonical filename for listings.
        if (LittleFS.exists(filename)) LittleFS.remove(filename);
        if (LittleFS.rename(backupFilename, filename)) {
            Serial.printf("История: восстановлен %s из backup\n", filename.c_str());
        } else {
            Serial.println("История: не удалось вернуть backup на место");
        }
    }

    // Загрузить данные из JSON в структуру
    history.id = doc["id"].as<String>();
    history.version = doc["version"].as<String>();

    history.metadata.startTime = doc["metadata"]["startTime"];
    history.metadata.endTime = doc["metadata"]["endTime"];
    history.metadata.duration = doc["metadata"]["duration"];
    history.metadata.completedSuccessfully = doc["metadata"]["completedSuccessfully"];
    history.metadata.deviceId = doc["metadata"]["deviceId"].as<String>();

    history.process.type = doc["process"]["type"].as<String>();
    history.process.mode = doc["process"]["mode"].as<String>();
    history.process.profileId = doc["process"]["profileId"].as<String>();
    history.process.profile = doc["process"]["profile"].as<String>();

    history.parameters.targetPower = doc["parameters"]["targetPower"];
    history.parameters.headVolume = doc["parameters"]["headVolume"];
    history.parameters.bodyVolume = doc["parameters"]["bodyVolume"];
    history.parameters.tailVolume = doc["parameters"]["tailVolume"];
    history.parameters.pumpSpeedHead = doc["parameters"]["pumpSpeedHead"];
    history.parameters.pumpSpeedBody = doc["parameters"]["pumpSpeedBody"];
    history.parameters.stabilizationTime = doc["parameters"]["stabilizationTime"];
    history.parameters.wattControlEnabled = doc["parameters"]["wattControlEnabled"];
    history.parameters.smartDecrementEnabled = doc["parameters"]["smartDecrementEnabled"];

    // Загрузить метрики
    history.metrics.cube.min = doc["metrics"]["temperatures"]["cube"]["min"];
    history.metrics.cube.max = doc["metrics"]["temperatures"]["cube"]["max"];
    history.metrics.cube.avg = doc["metrics"]["temperatures"]["cube"]["avg"];
    history.metrics.cube.final = doc["metrics"]["temperatures"]["cube"]["final"];

    history.metrics.columnBottom.min = doc["metrics"]["temperatures"]["columnBottom"]["min"];
    history.metrics.columnBottom.max = doc["metrics"]["temperatures"]["columnBottom"]["max"];
    history.metrics.columnBottom.avg = doc["metrics"]["temperatures"]["columnBottom"]["avg"];
    history.metrics.columnBottom.final = doc["metrics"]["temperatures"]["columnBottom"]["final"];

    history.metrics.columnTop.min = doc["metrics"]["temperatures"]["columnTop"]["min"];
    history.metrics.columnTop.max = doc["metrics"]["temperatures"]["columnTop"]["max"];
    history.metrics.columnTop.avg = doc["metrics"]["temperatures"]["columnTop"]["avg"];
    history.metrics.columnTop.final = doc["metrics"]["temperatures"]["columnTop"]["final"];

    history.metrics.deflegmator.min = doc["metrics"]["temperatures"]["deflegmator"]["min"];
    history.metrics.deflegmator.max = doc["metrics"]["temperatures"]["deflegmator"]["max"];
    history.metrics.deflegmator.avg = doc["metrics"]["temperatures"]["deflegmator"]["avg"];
    history.metrics.deflegmator.final = doc["metrics"]["temperatures"]["deflegmator"]["final"];

    history.metrics.energyUsed = doc["metrics"]["power"]["energyUsed"];
    history.metrics.avgPower = doc["metrics"]["power"]["avgPower"];
    history.metrics.peakPower = doc["metrics"]["power"]["peakPower"];

    history.metrics.totalVolume = doc["metrics"]["pump"]["totalVolume"];
    history.metrics.avgSpeed = doc["metrics"]["pump"]["avgSpeed"];
    history.metrics.minProcessHealth = doc["metrics"]["indicators"]["processHealth"]["min"] | 0.0f;
    history.metrics.avgProcessHealth = doc["metrics"]["indicators"]["processHealth"]["avg"] | 0.0f;
    history.metrics.avgStabilityIndex = doc["metrics"]["indicators"]["stabilityIndexAvg"] | 0.0f;
    history.metrics.minCoolingMarginC = doc["metrics"]["indicators"]["coolingMarginC"]["min"] | 0.0f;
    history.metrics.avgCoolingMarginC = doc["metrics"]["indicators"]["coolingMarginC"]["avg"] | 0.0f;
    history.metrics.maxFloodRisk = doc["metrics"]["indicators"]["floodRisk"]["max"] | 0.0f;
    history.metrics.avgFloodRisk = doc["metrics"]["indicators"]["floodRisk"]["avg"] | 0.0f;
    history.metrics.lastHeadsCompletionScore =
        doc["metrics"]["indicators"]["headsCompletionScoreFinal"] | 0.0f;
    history.metrics.lastBodyEndScore =
        doc["metrics"]["indicators"]["bodyEndScoreFinal"] | 0.0f;
    history.metrics.takeoffAllowedSamples =
        doc["metrics"]["indicators"]["takeoffAllowedSamples"] | 0;
    history.metrics.sensorFreshnessOkSamples =
        doc["metrics"]["indicators"]["sensorFreshnessOkSamples"] | 0;
    history.metrics.indicatorSamples = doc["metrics"]["indicators"]["samples"] | 0;

    // Загрузить фазы
    history.phases.clear();
    JsonArray phases = doc["phases"];
    for (JsonObject phase : phases) {
        ProcessPhase p;
        p.name = phase["name"].as<String>();
        p.startTime = phase["startTime"];
        p.endTime = phase["endTime"];
        p.duration = phase["duration"];
        p.startTemp = phase["startTemp"];
        p.endTemp = phase["endTemp"];
        p.volume = phase["volume"];
        p.avgSpeed = phase["avgSpeed"];
        p.reasonCode = phase["reasonCode"].as<String>();
        p.operatorMessage = phase["operatorMessage"].as<String>();
        readControlStats(phase["control"].as<JsonObjectConst>(), p.control);
        history.phases.push_back(p);
    }

    // Загрузить временные ряды
    history.timeseries.clear();
    JsonArray data = doc["timeseries"]["data"];
    for (JsonObject point : data) {
        TimeseriesPoint p;
        p.time = point["time"];
        p.cube = point["cube"];
        p.columnTop = point["columnTop"];
        p.columnBottom = point["columnBottom"];
        p.deflegmator = point["deflegmator"];
        p.power = point["power"];
        p.voltage = point["voltage"];
        p.current = point["current"];
        p.pumpSpeed = point["pumpSpeed"];
        p.processHealth = point["processHealth"] | 0.0f;
        p.stabilityIndex = point["stabilityIndex"] | 0.0f;
        p.floodRisk = point["floodRisk"] | 0.0f;
        p.coolingMarginC = point["coolingMarginC"] | 0.0f;
        p.headsCompletionScore = point["headsCompletionScore"] | 0.0f;
        p.bodyEndScore = point["bodyEndScore"] | 0.0f;
        p.takeoffAllowed = point["takeoffAllowed"] | false;
        p.sensorFreshnessOk = point["sensorFreshnessOk"] | false;
        history.timeseries.push_back(p);
    }

    // Загрузить результаты
    history.results.headsCollected = doc["results"]["headsCollected"];
    history.results.bodyCollected = doc["results"]["bodyCollected"];
    history.results.tailsCollected = doc["results"]["tailsCollected"];
    history.results.totalCollected = doc["results"]["totalCollected"];
    history.results.status = doc["results"]["status"].as<String>();

    history.results.errors.clear();
    JsonArray errors = doc["results"]["errors"];
    for (JsonObject error : errors) {
        ProcessWarning w;
        w.time = error["time"];
        w.message = error["message"].as<String>();
        w.severity = error["severity"].as<String>();
        w.reasonCode = error["reasonCode"].as<String>();
        w.operatorMessage = error["operatorMessage"].as<String>();
        history.results.errors.push_back(w);
    }

    history.results.warnings.clear();
    JsonArray warnings = doc["results"]["warnings"];
    for (JsonObject warning : warnings) {
        ProcessWarning w;
        w.time = warning["time"];
        w.message = warning["message"].as<String>();
        w.severity = warning["severity"].as<String>();
        w.reasonCode = warning["reasonCode"].as<String>();
        w.operatorMessage = warning["operatorMessage"].as<String>();
        history.results.warnings.push_back(w);
    }

    history.advisorSnapshot = ProcessAdvisorSnapshot();
    JsonObject advisor = doc["advisorSnapshot"];
    if (!advisor.isNull()) {
        history.advisorSnapshot.schemaVersion =
            advisor["schemaVersion"].as<String>();
        history.advisorSnapshot.createdAt = advisor["createdAt"] | 0;
        history.advisorSnapshot.baselineProcessId =
            advisor["baselineProcessId"].as<String>();
        history.advisorSnapshot.baselineProfile =
            advisor["baselineProfile"].as<String>();

        history.advisorSnapshot.items.clear();
        JsonArray advisorItems = advisor["items"];
        for (JsonObject advisorItem : advisorItems) {
            ProcessAdvisorItem item;
            item.kind = advisorItem["kind"].as<String>();
            item.code = advisorItem["code"].as<String>();
            item.tone = advisorItem["tone"].as<String>();
            item.title = advisorItem["title"].as<String>();
            item.detail = advisorItem["detail"].as<String>();
            item.action = advisorItem["action"].as<String>();
            item.parameterKey = advisorItem["parameterKey"].as<String>();
            item.previousValue = advisorItem["previousValue"] | 0.0f;
            item.suggestedValue = advisorItem["suggestedValue"] | 0.0f;
            history.advisorSnapshot.items.push_back(item);
        }
    }

    history.notes = doc["notes"].as<String>();
    readControlStats(doc["controlStats"].as<JsonObjectConst>(),
                     history.controlStats);

    Serial.printf("Процесс загружен: %s\n", id.c_str());
    return true;
}

bool updateProcessAdvisorSnapshot(const String& id,
                                  const ProcessAdvisorSnapshot& snapshot) {
    ProcessHistory history;
    if (!loadProcessHistory(id, history)) {
        return false;
    }

    history.advisorSnapshot = snapshot;

    // saveProcessHistory atomically replaces the file and keeps a backup; the
    // original is no longer deleted before the updated JSON is safely written.
    return saveProcessHistory(history);
}

// ============================================================================
// Получение списка всех процессов
// ============================================================================

namespace {

struct SafetyListSummary {
    bool trip = false;
    bool ack = false;
    bool reset = false;
    bool recovery = false;
    bool limited = false;
};

bool isSafetyReasonCode(const String& reasonCode) {
    return reasonCode.startsWith("RC_SAFETY_");
}

bool looksLikeSafetyMessage(const String& rawMessage) {
    String message = rawMessage;
    message.toLowerCase();
    return message.indexOf("safety") >= 0 ||
           message.indexOf("авар") >= 0 ||
           message.indexOf("перегрев") >= 0 ||
           message.indexOf("давлен") >= 0;
}

void applySafetyReasonCode(const String& reasonCode, SafetyListSummary& summary) {
    if (reasonCode == "RC_SAFETY_ACKNOWLEDGED") {
        summary.ack = true;
    } else if (reasonCode == "RC_SAFETY_RESET_COMPLETED") {
        summary.reset = true;
    } else if (reasonCode == "RC_SAFETY_RECOVERY_ENTERED" ||
               reasonCode == "RC_SAFETY_RECOVERY_EXITED") {
        summary.recovery = true;
    } else if (reasonCode == "RC_SAFETY_LIMIT_POWER" ||
               reasonCode == "RC_SAFETY_LIMIT_TAKEOFF" ||
               reasonCode == "RC_SAFETY_PHASE_BLOCKED") {
        summary.limited = true;
    } else if (reasonCode == "RC_SAFETY_TRIP_PRESSURE" ||
               reasonCode == "RC_SAFETY_TRIP_SENSOR" ||
               reasonCode == "RC_SAFETY_TRIP_OVERHEAT" ||
               reasonCode == "RC_SAFETY_TRIP_POWER" ||
               reasonCode == "RC_SAFETY_TRIP_GENERIC") {
        summary.trip = true;
    }
}

void applySafetyEventSummary(const JsonArrayConst& events, bool isError,
                             SafetyListSummary& summary) {
    for (JsonObjectConst event : events) {
        const String reasonCode = event["reasonCode"].as<String>();
        if (isSafetyReasonCode(reasonCode)) {
            applySafetyReasonCode(reasonCode, summary);
            continue;
        }

        const String message = event["message"].as<String>();
        if (isError && looksLikeSafetyMessage(message)) {
            summary.trip = true;
        } else if (!isError && looksLikeSafetyMessage(message)) {
            summary.limited = true;
        }
    }
}

void finalizeSafetySummary(ProcessListItem& item,
                           const SafetyListSummary& summary) {
    item.safetyTrip = summary.trip;
    item.safetyAck = summary.ack;
    item.safetyReset = summary.reset;
    item.safetyRecovery = summary.recovery;
    item.safetyLimited = summary.limited;

    if (summary.reset) {
        item.safetyState = "reset";
        item.safetySummary = summary.ack ? "ACK + RESET" : "RESET";
    } else if (summary.ack) {
        item.safetyState = "acked";
        item.safetySummary = summary.recovery ? "ACK + RECOVERY" : "ACK";
    } else if (summary.recovery) {
        item.safetyState = "recovery";
        item.safetySummary = "RECOVERY";
    } else if (summary.trip) {
        item.safetyState = "trip";
        item.safetySummary = "TRIP";
    } else if (summary.limited) {
        item.safetyState = "limited";
        item.safetySummary = "LIMITED";
    } else {
        item.safetyState = "none";
        item.safetySummary = "";
    }
}

void applyLastPhaseSummary(const JsonArrayConst& phases, ProcessListItem& item) {
    if (phases.isNull() || phases.size() == 0) {
        return;
    }

    JsonObjectConst phase = phases[phases.size() - 1].as<JsonObjectConst>();
    item.lastPhaseName = phase["name"].as<String>();
    item.lastReasonCode = phase["reasonCode"].as<String>();
    item.lastOperatorMessage = phase["operatorMessage"].as<String>();
}

bool applyLastMatchingEvent(const JsonArrayConst& events, ProcessListItem& item,
                            bool safetyOnly) {
    if (events.isNull() || events.size() == 0) {
        return false;
    }

    for (size_t index = events.size(); index > 0; --index) {
        JsonObjectConst event = events[index - 1].as<JsonObjectConst>();
        const String reasonCode = event["reasonCode"].as<String>();
        const String message = event["message"].as<String>();

        if (safetyOnly && !isSafetyReasonCode(reasonCode) &&
            !looksLikeSafetyMessage(message)) {
            continue;
        }

        item.completionReasonCode = reasonCode;
        item.completionOperatorMessage =
            event["operatorMessage"].as<String>();
        if (item.completionOperatorMessage.isEmpty()) {
            item.completionOperatorMessage = message;
        }
        return true;
    }

    return false;
}

void applyCompletionSummary(const JsonArrayConst& errors,
                            const JsonArrayConst& warnings,
                            const SafetyListSummary& safetySummary,
                            ProcessListItem& item) {
    if (item.status == "completed") {
        item.completionState = "completed";
        item.completionReasonCode = item.lastReasonCode;
        item.completionOperatorMessage = item.lastOperatorMessage;
        return;
    }

    if (safetySummary.trip || item.status == "error") {
        item.completionState = "safety_stop";
        if (!applyLastMatchingEvent(errors, item, true)) {
            applyLastMatchingEvent(warnings, item, true);
        }
        if (item.completionReasonCode.isEmpty()) {
            item.completionReasonCode = item.lastReasonCode;
        }
        if (item.completionOperatorMessage.isEmpty()) {
            item.completionOperatorMessage = item.lastOperatorMessage;
        }
        return;
    }

    if (item.status == "stopped") {
        item.completionState = "operator_stop";
        item.completionReasonCode = item.lastReasonCode;
        item.completionOperatorMessage = item.lastOperatorMessage;
        return;
    }

    item.completionState = item.status;
    item.completionReasonCode = item.lastReasonCode;
    item.completionOperatorMessage = item.lastOperatorMessage;
}

void applyIndicatorSummary(const JsonObjectConst& indicatorsDoc,
                           ProcessListItem& item) {
    if (indicatorsDoc.isNull()) {
        return;
    }

    const uint16_t samples = indicatorsDoc["samples"] | 0;
    item.indicatorSamples = samples;
    item.indicatorsAvailable = samples > 0;
    item.avgProcessHealth =
        indicatorsDoc["processHealth"]["avg"] | 0.0f;
    item.minProcessHealth =
        indicatorsDoc["processHealth"]["min"] | 0.0f;
    item.avgStabilityIndex =
        indicatorsDoc["stabilityIndexAvg"] | 0.0f;
    item.minCoolingMarginC =
        indicatorsDoc["coolingMarginC"]["min"] | 0.0f;
    item.maxFloodRisk =
        indicatorsDoc["floodRisk"]["max"] | 0.0f;

    if (samples > 0) {
        item.takeoffShare =
            static_cast<float>(indicatorsDoc["takeoffAllowedSamples"] | 0) /
            static_cast<float>(samples);
        item.freshnessShare =
            static_cast<float>(indicatorsDoc["sensorFreshnessOkSamples"] | 0) /
            static_cast<float>(samples);
    }
}

} // namespace

std::vector<ProcessListItem> getProcessList() {
    std::vector<ProcessListItem> list;

    File root = LittleFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory()) {
        return list;
    }

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String filename = file.name();

            // Проверить, что это файл процесса
            if (filename.startsWith("process_") && filename.endsWith(".json")) {
                // Быстрая загрузка только необходимых полей
                JsonDocument doc;
                DeserializationError error = deserializeJson(doc, file);

                if (!error) {
                    ProcessListItem item;
                    SafetyListSummary safetySummary;
                    item.id = doc["id"].as<String>();
                    item.type = doc["process"]["type"].as<String>();
                    item.mode = doc["process"]["mode"].as<String>();
                    item.profileId = doc["process"]["profileId"].as<String>();
                    item.profile = doc["process"]["profile"].as<String>();
                    item.startTime = doc["metadata"]["startTime"];
                    item.completedSuccessfully =
                        doc["metadata"]["completedSuccessfully"] | false;
                    item.duration = doc["metadata"]["duration"];
                    item.status = doc["results"]["status"].as<String>();
                    item.totalVolume = doc["results"]["totalCollected"];
                    applyLastPhaseSummary(
                        doc["phases"].as<JsonArrayConst>(), item);
                    applySafetyEventSummary(
                        doc["results"]["errors"].as<JsonArrayConst>(), true,
                        safetySummary);
                    applySafetyEventSummary(
                        doc["results"]["warnings"].as<JsonArrayConst>(), false,
                        safetySummary);
                    finalizeSafetySummary(item, safetySummary);
                    applyCompletionSummary(
                        doc["results"]["errors"].as<JsonArrayConst>(),
                        doc["results"]["warnings"].as<JsonArrayConst>(),
                        safetySummary, item);
                    applyIndicatorSummary(
                        doc["metrics"]["indicators"].as<JsonObjectConst>(),
                        item);

                    list.push_back(item);
                }
            }
        }
        file = root.openNextFile();
    }

    // Сортировать по времени (новые первые)
    std::sort(list.begin(), list.end(), [](const ProcessListItem& a, const ProcessListItem& b) {
        return a.startTime > b.startTime;
    });

    return list;
}

// ============================================================================
// Удаление процесса
// ============================================================================

bool deleteProcess(const String& id) {
    String filename = String(HISTORY_DIR) + "/process_" + id + ".json";

    if (!LittleFS.exists(filename)) {
        Serial.printf("Файл не найден: %s\n", filename.c_str());
        return false;
    }

    if (LittleFS.remove(filename)) {
        Serial.printf("Процесс удалён: %s\n", id.c_str());
        return true;
    }

    return false;
}

// ============================================================================
// Очистка всей истории
// ============================================================================

bool clearHistory() {
    File root = LittleFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory()) {
        return false;
    }

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String filename = file.name();
            LittleFS.remove(filename);
        }
        file = root.openNextFile();
    }

    Serial.println("Вся история очищена");
    return true;
}

// ============================================================================
// Ротация файлов истории
// ============================================================================

void rotateHistory(const String& protectedId) {
    struct Entry {
        String path;
        size_t size;
        uint64_t modified;
        uint64_t tie;
    };
    std::vector<Entry> entries;
    size_t totalSize = 0;

    // Собрать список файлов и их размеры
    File root = LittleFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory()) {
        return;
    }

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String filename = file.name();
            if (filename.startsWith("process_") && filename.endsWith(".json")) {
                Entry e{filename, static_cast<size_t>(file.size()),
                        static_cast<uint64_t>(file.getLastWrite()), 0};
                for (size_t i = 0; i < filename.length(); ++i) {
                    const char c = filename.charAt(i);
                    if (c >= '0' && c <= '9') e.tie = e.tie * 10ULL + (c - '0');
                }
                entries.push_back(e);
                totalSize += e.size;
            }
        }
        file = root.openNextFile();
    }

    // mtime is authoritative; numeric name digits break ties without relying
    // on lexicographic order of uptime-based names ("1000" vs "999").
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.modified != b.modified) return a.modified < b.modified;
        return a.tie < b.tie;
    });
    size_t cursor = 0;
    const String protectedPath = protectedId.length() > 0
        ? String(HISTORY_DIR) + "/process_" + protectedId + ".json"
        : String();
    while ((entries.size() > MAX_HISTORY_FILES ||
            totalSize > MAX_HISTORY_SIZE) && cursor < entries.size()) {
        if (entries.size() <= 1) break;
        const Entry& oldest = entries[cursor];
        if (protectedPath.length() > 0 && oldest.path == protectedPath) {
            ++cursor;
            continue;
        }
        Serial.printf("Удаление старого файла истории: %s\n", oldest.path.c_str());
        if (LittleFS.remove(oldest.path)) {
            totalSize -= oldest.size;
            entries.erase(entries.begin() + cursor);
        } else {
            Serial.printf("Ошибка удаления файла истории: %s\n", oldest.path.c_str());
            ++cursor;
        }
    }
}

// ============================================================================
// Вспомогательные функции
// ============================================================================

uint16_t getHistoryCount() {
    uint16_t count = 0;

    File root = LittleFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory()) {
        return 0;
    }

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String filename = file.name();
            if (filename.startsWith("process_") && filename.endsWith(".json")) {
                count++;
            }
        }
        file = root.openNextFile();
    }

    return count;
}

size_t getHistorySize() {
    size_t totalSize = 0;

    File root = LittleFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory()) {
        return 0;
    }

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String filename = file.name();
            if (filename.startsWith("process_") && filename.endsWith(".json")) {
                totalSize += file.size();
            }
        }
        file = root.openNextFile();
    }

    return totalSize;
}

namespace {
void appendWarningJson(JsonArray array, const std::vector<ProcessWarning>& warnings) {
    for (const auto& warning : warnings) {
        JsonObject item = array.add<JsonObject>();
        item["time"] = warning.time;
        item["message"] = warning.message;
        item["severity"] = warning.severity;
        if (!warning.reasonCode.isEmpty()) {
            item["reasonCode"] = warning.reasonCode;
        }
        if (!warning.operatorMessage.isEmpty()) {
            item["operatorMessage"] = warning.operatorMessage;
        }
    }
}

void appendAdvisorSnapshotJson(JsonDocument& doc,
                               const ProcessAdvisorSnapshot& snapshot) {
    if (snapshot.schemaVersion.isEmpty() && snapshot.baselineProcessId.isEmpty() &&
        snapshot.items.empty()) {
        return;
    }

    JsonObject advisor = doc["advisorSnapshot"].to<JsonObject>();
    advisor["schemaVersion"] = snapshot.schemaVersion;
    advisor["createdAt"] = snapshot.createdAt;
    advisor["baselineProcessId"] = snapshot.baselineProcessId;
    advisor["baselineProfile"] = snapshot.baselineProfile;

    JsonArray advisorItems = advisor["items"].to<JsonArray>();
    for (const auto& item : snapshot.items) {
        JsonObject advisorItem = advisorItems.add<JsonObject>();
        advisorItem["kind"] = item.kind;
        advisorItem["code"] = item.code;
        advisorItem["tone"] = item.tone;
        advisorItem["title"] = item.title;
        advisorItem["detail"] = item.detail;
        advisorItem["action"] = item.action;
        if (!item.parameterKey.isEmpty()) {
            advisorItem["parameterKey"] = item.parameterKey;
        }
        if (item.previousValue != 0.0f) {
            advisorItem["previousValue"] = item.previousValue;
        }
        if (item.suggestedValue != 0.0f) {
            advisorItem["suggestedValue"] = item.suggestedValue;
        }
    }
}

void appendProcessHistoryJson(JsonDocument& doc, const ProcessHistory& history) {
    doc["id"] = history.id;
    doc["version"] = history.version;

    JsonObject metadata = doc["metadata"].to<JsonObject>();
    metadata["startTime"] = history.metadata.startTime;
    metadata["endTime"] = history.metadata.endTime;
    metadata["duration"] = history.metadata.duration;
    metadata["completedSuccessfully"] = history.metadata.completedSuccessfully;
    metadata["deviceId"] = history.metadata.deviceId;

    JsonObject process = doc["process"].to<JsonObject>();
    process["type"] = history.process.type;
    process["mode"] = history.process.mode;
    process["profileId"] = history.process.profileId;
    process["profile"] = history.process.profile;

    JsonObject parameters = doc["parameters"].to<JsonObject>();
    parameters["targetPower"] = history.parameters.targetPower;
    parameters["headVolume"] = history.parameters.headVolume;
    parameters["bodyVolume"] = history.parameters.bodyVolume;
    parameters["tailVolume"] = history.parameters.tailVolume;
    parameters["pumpSpeedHead"] = history.parameters.pumpSpeedHead;
    parameters["pumpSpeedBody"] = history.parameters.pumpSpeedBody;
    parameters["stabilizationTime"] = history.parameters.stabilizationTime;
    parameters["wattControlEnabled"] = history.parameters.wattControlEnabled;
    parameters["smartDecrementEnabled"] = history.parameters.smartDecrementEnabled;

    JsonObject metrics = doc["metrics"].to<JsonObject>();
    JsonObject temps = metrics["temperatures"].to<JsonObject>();

    JsonObject cube = temps["cube"].to<JsonObject>();
    cube["min"] = history.metrics.cube.min;
    cube["max"] = history.metrics.cube.max;
    cube["avg"] = history.metrics.cube.avg;
    cube["final"] = history.metrics.cube.final;

    JsonObject columnBottom = temps["columnBottom"].to<JsonObject>();
    columnBottom["min"] = history.metrics.columnBottom.min;
    columnBottom["max"] = history.metrics.columnBottom.max;
    columnBottom["avg"] = history.metrics.columnBottom.avg;
    columnBottom["final"] = history.metrics.columnBottom.final;

    JsonObject columnTop = temps["columnTop"].to<JsonObject>();
    columnTop["min"] = history.metrics.columnTop.min;
    columnTop["max"] = history.metrics.columnTop.max;
    columnTop["avg"] = history.metrics.columnTop.avg;
    columnTop["final"] = history.metrics.columnTop.final;

    JsonObject deflegmator = temps["deflegmator"].to<JsonObject>();
    deflegmator["min"] = history.metrics.deflegmator.min;
    deflegmator["max"] = history.metrics.deflegmator.max;
    deflegmator["avg"] = history.metrics.deflegmator.avg;
    deflegmator["final"] = history.metrics.deflegmator.final;

    JsonObject power = metrics["power"].to<JsonObject>();
    power["energyUsed"] = history.metrics.energyUsed;
    power["avgPower"] = history.metrics.avgPower;
    power["peakPower"] = history.metrics.peakPower;

    JsonObject pump = metrics["pump"].to<JsonObject>();
    pump["totalVolume"] = history.metrics.totalVolume;
    pump["avgSpeed"] = history.metrics.avgSpeed;

    JsonObject indicators = metrics["indicators"].to<JsonObject>();
    JsonObject processHealth = indicators["processHealth"].to<JsonObject>();
    processHealth["min"] = history.metrics.minProcessHealth;
    processHealth["avg"] = history.metrics.avgProcessHealth;
    indicators["stabilityIndexAvg"] = history.metrics.avgStabilityIndex;

    JsonObject coolingMargin = indicators["coolingMarginC"].to<JsonObject>();
    coolingMargin["min"] = history.metrics.minCoolingMarginC;
    coolingMargin["avg"] = history.metrics.avgCoolingMarginC;

    JsonObject floodRisk = indicators["floodRisk"].to<JsonObject>();
    floodRisk["max"] = history.metrics.maxFloodRisk;
    floodRisk["avg"] = history.metrics.avgFloodRisk;

    indicators["headsCompletionScoreFinal"] = history.metrics.lastHeadsCompletionScore;
    indicators["bodyEndScoreFinal"] = history.metrics.lastBodyEndScore;
    indicators["takeoffAllowedSamples"] = history.metrics.takeoffAllowedSamples;
    indicators["sensorFreshnessOkSamples"] = history.metrics.sensorFreshnessOkSamples;
    indicators["samples"] = history.metrics.indicatorSamples;

    JsonArray phases = doc["phases"].to<JsonArray>();
    for (const auto& phase : history.phases) {
        JsonObject p = phases.add<JsonObject>();
        p["name"] = phase.name;
        p["startTime"] = phase.startTime;
        p["endTime"] = phase.endTime;
        p["duration"] = phase.duration;
        p["startTemp"] = phase.startTemp;
        p["endTemp"] = phase.endTemp;
        p["volume"] = phase.volume;
        p["avgSpeed"] = phase.avgSpeed;
        writeControlStats(p["control"].to<JsonObject>(), phase.control);
        if (!phase.reasonCode.isEmpty()) {
            p["reasonCode"] = phase.reasonCode;
        }
        if (!phase.operatorMessage.isEmpty()) {
            p["operatorMessage"] = phase.operatorMessage;
        }
    }

    JsonObject timeseries = doc["timeseries"].to<JsonObject>();
    timeseries["interval"] = TIMESERIES_INTERVAL;
    JsonArray data = timeseries["data"].to<JsonArray>();
    for (const auto& point : history.timeseries) {
        JsonObject p = data.add<JsonObject>();
        p["time"] = point.time;
        p["cube"] = point.cube;
        p["columnTop"] = point.columnTop;
        p["columnBottom"] = point.columnBottom;
        p["deflegmator"] = point.deflegmator;
        p["power"] = point.power;
        p["voltage"] = point.voltage;
        p["current"] = point.current;
        p["pumpSpeed"] = point.pumpSpeed;
        p["processHealth"] = point.processHealth;
        p["stabilityIndex"] = point.stabilityIndex;
        p["floodRisk"] = point.floodRisk;
        p["coolingMarginC"] = point.coolingMarginC;
        p["headsCompletionScore"] = point.headsCompletionScore;
        p["bodyEndScore"] = point.bodyEndScore;
        p["takeoffAllowed"] = point.takeoffAllowed;
        p["sensorFreshnessOk"] = point.sensorFreshnessOk;
    }

    JsonObject results = doc["results"].to<JsonObject>();
    results["headsCollected"] = history.results.headsCollected;
    results["bodyCollected"] = history.results.bodyCollected;
    results["tailsCollected"] = history.results.tailsCollected;
    results["totalCollected"] = history.results.totalCollected;
    results["status"] = history.results.status;
    appendWarningJson(results["errors"].to<JsonArray>(), history.results.errors);
    appendWarningJson(results["warnings"].to<JsonArray>(), history.results.warnings);

    appendAdvisorSnapshotJson(doc, history.advisorSnapshot);
    writeControlStats(doc["controlStats"].to<JsonObject>(), history.controlStats);
    doc["notes"] = history.notes;
}
} // namespace

// ============================================================================
// Экспорт в CSV
// ============================================================================

String exportProcessToCSV(const ProcessHistory& history) {
    String csv =
        "Time,Cube Temp,Column Top,Column Bottom,Deflegmator,Power,Voltage,Current,Pump "
        "Speed,Process Health,Stability Index,Flood Risk,Cooling Margin C,Heads Completion "
        "Score,Body End Score,Takeoff Allowed,Sensor Freshness Ok\n";

    for (const auto& point : history.timeseries) {
        csv += String(point.time) + ",";
        csv += String(point.cube, 1) + ",";
        csv += String(point.columnTop, 1) + ",";
        csv += String(point.columnBottom, 1) + ",";
        csv += String(point.deflegmator, 1) + ",";
        csv += String(point.power) + ",";
        csv += String(point.voltage, 1) + ",";
        csv += String(point.current, 2) + ",";
        csv += String(point.pumpSpeed) + ",";
        csv += String(point.processHealth, 3) + ",";
        csv += String(point.stabilityIndex, 3) + ",";
        csv += String(point.floodRisk, 3) + ",";
        csv += String(point.coolingMarginC, 2) + ",";
        csv += String(point.headsCompletionScore, 3) + ",";
        csv += String(point.bodyEndScore, 3) + ",";
        csv += String(point.takeoffAllowed ? 1 : 0) + ",";
        csv += String(point.sensorFreshnessOk ? 1 : 0) + "\n";
    }

    return csv;
}

// ============================================================================
// Экспорт в JSON
// ============================================================================

String exportProcessToJSON(const ProcessHistory& history) {
    JsonDocument doc;
    appendProcessHistoryJson(doc, history);

    String json;
    serializeJson(doc, json);
    return json;
}

// ============================================================================
// ProcessRecorder - класс для записи процесса в реальном времени
// ============================================================================

ProcessRecorder::ProcessRecorder()
    : recording(false), lastTimeseriesTime(0), lastControlSampleTime(0),
      recordingStartUptimeSec(0) {
}

void ProcessRecorder::startRecording(const String& type, const String& mode) {
    currentHistory = ProcessHistory();
    recording = true;
    lastTimeseriesTime = 0;
    lastControlSampleTime = 0;
    runControlStats = ControlStatsLogic::Stats();
    phaseControlStats = ControlStatsLogic::Stats();

    recordingStartUptimeSec = millis() / 1000;
    const time_t unixNow = time(nullptr);
    const bool rtcValid = unixNow >= 1704067200;
    char idBuffer[40] = "";
    HistoryIdLogic::buildRunId(idBuffer, sizeof(idBuffer),
                               rtcValid ? static_cast<uint32_t>(unixNow) : 0,
                               rtcValid, recordingStartUptimeSec, esp_random());
    String baseId(idBuffer);
    currentHistory.id = baseId;
    for (uint16_t suffix = 1;
         LittleFS.exists(String(HISTORY_DIR) + "/process_" + currentHistory.id + ".json") &&
         suffix < 1000; ++suffix) {
        currentHistory.id = baseId + "_" + String(suffix);
    }
    currentHistory.version = FIRMWARE_VERSION;
    currentHistory.metadata.startTime = rtcValid ? static_cast<uint32_t>(unixNow) : 0;
    currentHistory.process.type = type;
    currentHistory.process.mode = mode;

    Serial.printf("Начата запись процесса: %s (%s)\n", type.c_str(), mode.c_str());
}

void ProcessRecorder::stopRecording(bool success) {
    if (!recording) return;

    const uint32_t now = millis() / 1000;
    currentHistory.metadata.duration = now - recordingStartUptimeSec;
    currentHistory.metadata.endTime =
        currentHistory.metadata.startTime > 0
            ? currentHistory.metadata.startTime + currentHistory.metadata.duration
            : 0;
    currentHistory.metadata.completedSuccessfully = success;
    currentHistory.results.status = success ? "completed" : "stopped";

    // Агрегаты управления за весь прогон
    currentHistory.controlStats = runControlStats;

    // Вычислить метрики
    calculateMetrics();

    // Сохранить в SPIFFS
    if (saveProcessHistory(currentHistory)) {
        updateProfileLearning(currentHistory);
    } else {
        Serial.println("Ошибка: прогон не сохранён, профиль не обучается по неполным данным");
    }

    recording = false;
    Serial.println("Запись процесса завершена");
}

void ProcessRecorder::addTimeseriesPoint(const TimeseriesPoint& point) {
    if (!recording) return;

    uint32_t now = millis() / 1000;

    // Добавлять точку только если прошёл интервал
    if (now - lastTimeseriesTime >= TIMESERIES_INTERVAL) {
        // Keep memory bounded for long NBK/fermentation runs: once the buffer
        // reaches the cap, keep every second point before adding a new one.
        if (currentHistory.timeseries.size() >= MAX_TIMESERIES_POINTS) {
            size_t write = 0;
            for (size_t read = 0; read < currentHistory.timeseries.size(); read += 2) {
                if (write != read) currentHistory.timeseries[write] = currentHistory.timeseries[read];
                ++write;
            }
            currentHistory.timeseries.resize(write);
        }
        currentHistory.timeseries.push_back(point);
        lastTimeseriesTime = now;
        // Periodic checkpoint of the active run. A power loss between final
        // saves then leaves a valid JSON snapshot instead of losing the run.
        saveProcessHistory(currentHistory);
    }
}

void ProcessRecorder::addControlSample(const ControlStatsLogic::Sample& sample,
                                       uint32_t nowMs) {
    if (!recording) return;

    // One sample per second, gated here so every caller can push at control
    // loop speed without knowing the storage cadence.
    uint32_t dtSec = 1;
    if (lastControlSampleTime != 0) {
        const uint32_t elapsedMs = nowMs - lastControlSampleTime;
        if (elapsedMs < 1000UL) return;
        dtSec = elapsedMs / 1000UL;
    }
    lastControlSampleTime = nowMs;

    ControlStatsLogic::addSample(runControlStats, sample, dtSec);
    ControlStatsLogic::addSample(phaseControlStats, sample, dtSec);
}

void ProcessRecorder::setParameters(const ProcessParameters& params) {
    currentHistory.parameters = params;
}

void ProcessRecorder::addPhase(ProcessPhase& phase) {
    // The phase object is built by the caller at the moment the phase ends;
    // attach the control aggregates accumulated since the previous boundary
    // and start a fresh window for the next phase.
    phase.control = phaseControlStats;
    phaseControlStats = ControlStatsLogic::Stats();
    currentHistory.phases.push_back(phase);
}

void ProcessRecorder::addWarning(const String& message, const String& severity,
                                 const String& reasonCode,
                                 const String& operatorMessage) {
    if (!recording) return;

    ProcessWarning warning;
    warning.time = millis() / 1000;
    warning.message = message;
    warning.severity = severity;
    warning.reasonCode = reasonCode;
    warning.operatorMessage = operatorMessage;

    if (severity == "error") {
        currentHistory.results.errors.push_back(warning);
    } else {
        currentHistory.results.warnings.push_back(warning);
    }
}

void ProcessRecorder::setResults(const ProcessResults& results) {
    currentHistory.results = results;
}

void ProcessRecorder::setNotes(const String& notes) {
    currentHistory.notes = notes;
}

ProcessHistory& ProcessRecorder::getHistory() {
    return currentHistory;
}

void ProcessRecorder::calculateMetrics() {
    // Вычислить метрики из временных рядов
    if (currentHistory.timeseries.empty()) return;

    // Температуры куба
    float cubeMin = 999.0f, cubeMax = -999.0f, cubeSum = 0.0f;
    float colTopMin = 999.0f, colTopMax = -999.0f, colTopSum = 0.0f;
    float colBottomMin = 999.0f, colBottomMax = -999.0f, colBottomSum = 0.0f;
    float deflegMin = 999.0f, deflegMax = -999.0f, deflegSum = 0.0f;

    float processHealthMin = 999.0f;
    float processHealthSum = 0.0f;
    float stabilitySum = 0.0f;
    float coolingMarginMin = 999.0f;
    float coolingMarginSum = 0.0f;
    float floodRiskMax = -999.0f;
    float floodRiskSum = 0.0f;
    uint32_t takeoffAllowedSamples = 0;
    uint32_t sensorFreshnessOkSamples = 0;
    uint32_t powerSum = 0;
    uint16_t powerPeak = 0;
    uint32_t pumpSpeedSum = 0;

    for (const auto& point : currentHistory.timeseries) {
        // Куб
        if (point.cube < cubeMin) cubeMin = point.cube;
        if (point.cube > cubeMax) cubeMax = point.cube;
        cubeSum += point.cube;

        // Царга верх
        if (point.columnTop < colTopMin) colTopMin = point.columnTop;
        if (point.columnTop > colTopMax) colTopMax = point.columnTop;
        colTopSum += point.columnTop;

        // Царга низ
        if (point.columnBottom < colBottomMin) colBottomMin = point.columnBottom;
        if (point.columnBottom > colBottomMax) colBottomMax = point.columnBottom;
        colBottomSum += point.columnBottom;

        // Дефлегматор
        if (point.deflegmator < deflegMin) deflegMin = point.deflegmator;
        if (point.deflegmator > deflegMax) deflegMax = point.deflegmator;
        deflegSum += point.deflegmator;

        // Мощность
        powerSum += point.power;
        if (point.power > powerPeak) powerPeak = point.power;
        pumpSpeedSum += point.pumpSpeed;

        if (point.processHealth < processHealthMin) processHealthMin = point.processHealth;
        processHealthSum += point.processHealth;
        stabilitySum += point.stabilityIndex;

        if (point.coolingMarginC < coolingMarginMin) coolingMarginMin = point.coolingMarginC;
        coolingMarginSum += point.coolingMarginC;

        if (point.floodRisk > floodRiskMax) floodRiskMax = point.floodRisk;
        floodRiskSum += point.floodRisk;

        if (point.takeoffAllowed) takeoffAllowedSamples++;
        if (point.sensorFreshnessOk) sensorFreshnessOkSamples++;
    }

    size_t count = currentHistory.timeseries.size();

    currentHistory.metrics.cube.min = cubeMin;
    currentHistory.metrics.cube.max = cubeMax;
    currentHistory.metrics.cube.avg = cubeSum / count;
    currentHistory.metrics.cube.final = currentHistory.timeseries.back().cube;

    currentHistory.metrics.columnTop.min = colTopMin;
    currentHistory.metrics.columnTop.max = colTopMax;
    currentHistory.metrics.columnTop.avg = colTopSum / count;
    currentHistory.metrics.columnTop.final = currentHistory.timeseries.back().columnTop;

    currentHistory.metrics.columnBottom.min = colBottomMin;
    currentHistory.metrics.columnBottom.max = colBottomMax;
    currentHistory.metrics.columnBottom.avg = colBottomSum / count;
    currentHistory.metrics.columnBottom.final = currentHistory.timeseries.back().columnBottom;

    currentHistory.metrics.deflegmator.min = deflegMin;
    currentHistory.metrics.deflegmator.max = deflegMax;
    currentHistory.metrics.deflegmator.avg = deflegSum / count;
    currentHistory.metrics.deflegmator.final = currentHistory.timeseries.back().deflegmator;

    currentHistory.metrics.avgPower = powerSum / count;
    currentHistory.metrics.peakPower = powerPeak;
    currentHistory.metrics.avgSpeed = pumpSpeedSum / count;
    currentHistory.metrics.totalVolume = currentHistory.results.totalCollected;

    if (currentHistory.metrics.totalVolume == 0) {
        uint32_t phaseVolumeSum = 0;
        for (const auto& phase : currentHistory.phases) {
            phaseVolumeSum += phase.volume;
        }
        currentHistory.metrics.totalVolume = phaseVolumeSum;
    }

    currentHistory.metrics.minProcessHealth = processHealthMin;
    currentHistory.metrics.avgProcessHealth = processHealthSum / count;
    currentHistory.metrics.avgStabilityIndex = stabilitySum / count;
    currentHistory.metrics.minCoolingMarginC = coolingMarginMin;
    currentHistory.metrics.avgCoolingMarginC = coolingMarginSum / count;
    currentHistory.metrics.maxFloodRisk = floodRiskMax;
    currentHistory.metrics.avgFloodRisk = floodRiskSum / count;
    currentHistory.metrics.lastHeadsCompletionScore =
        currentHistory.timeseries.back().headsCompletionScore;
    currentHistory.metrics.lastBodyEndScore =
        currentHistory.timeseries.back().bodyEndScore;
    currentHistory.metrics.takeoffAllowedSamples = takeoffAllowedSamples;
    currentHistory.metrics.sensorFreshnessOkSamples = sensorFreshnessOkSamples;
    currentHistory.metrics.indicatorSamples = count;

    // Энергия = средняя мощность × время (в часах)
    currentHistory.metrics.energyUsed = (currentHistory.metrics.avgPower / 1000.0f) *
                                        (currentHistory.metadata.duration / 3600.0f);
}
