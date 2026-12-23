#include "settings_modules.h"

#include "interface/editable_field_descriptors.h"
#include "interface/webserver_shared.h"
#include "control/rect_validation_logic.h"
#include "storage/nvs_manager.h"

namespace {

void getRectFeedstockDefaults(uint8_t feedstock, float &headsPct,
                              float &bodyPct, float &tailsPct) {
  switch (feedstock) {
  case 0:
    headsPct = 6.0f;
    bodyPct = 84.0f;
    tailsPct = 10.0f;
    break;
  case 1:
    headsPct = 8.0f;
    bodyPct = 80.0f;
    tailsPct = 12.0f;
    break;
  case 2:
    headsPct = 7.0f;
    bodyPct = 81.0f;
    tailsPct = 12.0f;
    break;
  case 3:
    headsPct = 5.0f;
    bodyPct = 75.0f;
    tailsPct = 20.0f;
    break;
  case 4:
    headsPct = 8.0f;
    bodyPct = 74.0f;
    tailsPct = 18.0f;
    break;
  case 5:
    headsPct = 6.0f;
    bodyPct = 78.0f;
    tailsPct = 16.0f;
    break;
  case 6:
    headsPct = 7.0f;
    bodyPct = 79.0f;
    tailsPct = 14.0f;
    break;
  default:
    headsPct = RECT_HEADS_PERCENT_DEFAULT;
    bodyPct = RECT_BODY_PERCENT_DEFAULT;
    tailsPct = RECT_TAILS_PERCENT_DEFAULT;
    break;
  }
}

void normalizeRectFractions(RectParams &params) {
  params.headsPercent = EditableFields::normalize(
      EditableFields::Id::RECT_HEADS_PERCENT, params.headsPercent);
  params.bodyPercent = EditableFields::normalize(
      EditableFields::Id::RECT_BODY_PERCENT, params.bodyPercent);
  params.tailsPercent = EditableFields::normalize(
      EditableFields::Id::RECT_TAILS_PERCENT, params.tailsPercent);

  float sum = params.headsPercent + params.bodyPercent + params.tailsPercent;
  if (sum <= 100.0f) {
    return;
  }

  float excess = sum - 100.0f;
  if (params.tailsPercent >= excess) {
    params.tailsPercent -= excess;
    return;
  }

  excess -= params.tailsPercent;
  params.tailsPercent = 0.0f;
  params.bodyPercent = EditableFields::normalize(
      EditableFields::Id::RECT_BODY_PERCENT, params.bodyPercent - excess);
}

} // namespace

void registerModeSettingsApiRoutes(AsyncWebServer &server) {
  server.on("/api/settings/nbk", HTTP_GET,
            [](AsyncWebServerRequest *request) {
              JsonDocument doc;
              doc["powerW"] = g_settings.nbk.powerW;
              doc["pumpSpeedMlH"] = g_settings.nbk.pumpSpeedMlH;
              doc["columnBottomTempThresholdC"] =
                  g_settings.nbk.columnBottomTempThresholdC;
              doc["feedBackend"] = "peristaltic_internal";
              doc["topTempCorrectionEnabled"] =
                  g_settings.nbk.topTempCorrectionEnabled;
              doc["columnTopTargetTempC"] =
                  g_settings.nbk.columnTopTargetTempC;
              doc["targetVolumeMl"] = g_settings.nbk.targetVolumeMl;

              String json;
              serializeJson(doc, json);
              request->send(200, "application/json", json);
            });

  server.on(
      "/api/settings/nbk", HTTP_POST,
      [](AsyncWebServerRequest *request) {}, NULL,
      [](AsyncWebServerRequest *request, uint8_t *data, size_t len,
         size_t index, size_t total) {
        JsonDocument doc;
        if (!deserializeRequestJsonBody(
                request, data, len, index, total, doc,
                "{\"success\":false,\"error\":\"Invalid JSON\"}")) {
          return;
        }

        if (!doc["powerW"].isNull()) {
          g_settings.nbk.powerW = EditableFields::normalize(
              EditableFields::Id::NBK_POWER_W, doc["powerW"].as<float>());
        }
        if (!doc["pumpSpeedMlH"].isNull()) {
          g_settings.nbk.pumpSpeedMlH = EditableFields::normalize(
              EditableFields::Id::NBK_PUMP_SPEED_ML_H,
              doc["pumpSpeedMlH"].as<float>());
        }
        if (!doc["columnBottomTempThresholdC"].isNull()) {
          g_settings.nbk.columnBottomTempThresholdC = EditableFields::normalize(
              EditableFields::Id::NBK_BOTTOM_TEMP_C,
              doc["columnBottomTempThresholdC"].as<float>());
        }
        if (!doc["topTempCorrectionEnabled"].isNull()) {
          g_settings.nbk.topTempCorrectionEnabled =
              doc["topTempCorrectionEnabled"].as<bool>();
        }
        if (!doc["columnTopTargetTempC"].isNull()) {
          g_settings.nbk.columnTopTargetTempC = EditableFields::normalize(
              EditableFields::Id::NBK_TOP_TARGET_TEMP_C,
              doc["columnTopTargetTempC"].as<float>());
        }
        if (!doc["targetVolumeMl"].isNull()) {
          g_settings.nbk.targetVolumeMl = EditableFields::normalize(
              EditableFields::Id::NBK_TARGET_VOLUME_ML,
              doc["targetVolumeMl"].as<float>());
        }

        if (!NVSManager::saveSettings(g_settings)) {
          sendJsonError(request, 500, "Failed to save settings");
          return;
        }

        sendJsonSuccess(request);
      });

  server.on("/api/settings/fermentation", HTTP_GET,
            [](AsyncWebServerRequest *request) {
              JsonDocument doc;
              doc["targetTempC"] = g_settings.fermentation.targetTempC;
              doc["hysteresisC"] = g_settings.fermentation.hysteresisC;
              doc["useHeater"] = g_settings.fermentation.useHeater;
              doc["useCooling"] = g_settings.fermentation.useCooling;
              doc["coolingMinOnSec"] = g_settings.fermentation.coolingMinOnSec;
              doc["coolingMinOffSec"] = g_settings.fermentation.coolingMinOffSec;
              doc["durationHours"] = g_settings.fermentation.durationHours;

              String json;
              serializeJson(doc, json);
              request->send(200, "application/json", json);
            });

  server.on(
      "/api/settings/fermentation", HTTP_POST,
      [](AsyncWebServerRequest *request) {}, NULL,
      [](AsyncWebServerRequest *request, uint8_t *data, size_t len,
         size_t index, size_t total) {
        JsonDocument doc;
        if (!deserializeRequestJsonBody(
                request, data, len, index, total, doc,
                "{\"success\":false,\"error\":\"Invalid JSON\"}")) {
          return;
        }

        if (!doc["targetTempC"].isNull()) {
          g_settings.fermentation.targetTempC = EditableFields::normalize(
              EditableFields::Id::FERM_TARGET_TEMP_C,
              doc["targetTempC"].as<float>());
        }
        if (!doc["hysteresisC"].isNull()) {
          g_settings.fermentation.hysteresisC = EditableFields::normalize(
              EditableFields::Id::FERM_HYSTERESIS_C,
              doc["hysteresisC"].as<float>());
        }
        if (!doc["useHeater"].isNull()) {
          g_settings.fermentation.useHeater = doc["useHeater"].as<bool>();
        }
        if (!doc["useCooling"].isNull()) {
          g_settings.fermentation.useCooling = doc["useCooling"].as<bool>();
        }
        if (!doc["coolingMinOnSec"].isNull()) {
          g_settings.fermentation.coolingMinOnSec =
              EditableFields::normalizeU16(
                  EditableFields::Id::FERM_COOLING_MIN_ON_SEC,
                  doc["coolingMinOnSec"].as<uint32_t>());
        }
        if (!doc["coolingMinOffSec"].isNull()) {
          g_settings.fermentation.coolingMinOffSec =
              EditableFields::normalizeU16(
                  EditableFields::Id::FERM_COOLING_MIN_OFF_SEC,
                  doc["coolingMinOffSec"].as<uint32_t>());
        }
        if (!doc["durationHours"].isNull()) {
          g_settings.fermentation.durationHours = EditableFields::normalizeU16(
              EditableFields::Id::FERM_DURATION_HOURS,
              doc["durationHours"].as<uint32_t>());
        }

        if (!NVSManager::saveSettings(g_settings)) {
          sendJsonError(request, 500, "Failed to save settings");
          return;
        }

        sendJsonSuccess(request);
      });

  server.on("/api/settings/rect", HTTP_GET,
            [](AsyncWebServerRequest *request) {
              JsonDocument doc;
              const RectParams &params = g_settings.rectParams;

              doc["feedstock"] = params.feedstock;
              doc["feedVolumeL"] = params.feedVolumeL;
              doc["feedAbvPercent"] = params.feedAbvPercent;
              doc["headsPercent"] = params.headsPercent;
              doc["bodyPercent"] = params.bodyPercent;
              doc["tailsPercent"] = params.tailsPercent;
              doc["headsSpeedMlHKw"] = params.headsSpeedMlHKw;
              doc["bodySpeedMlHKw"] = params.bodySpeedMlHKw;
              doc["stabilizationMin"] = params.stabilizationMin;
              doc["purgeMin"] = params.purgeMin;
              doc["baroCorrectionEnabled"] = params.baroCorrectionEnabled;
              doc["takeoffBackendType"] =
                  static_cast<uint8_t>(params.takeoffBackendType);
              doc["refluxMode"] = static_cast<uint8_t>(params.refluxMode);
              doc["srRatio"] = params.srRatio;
              doc["autonomousCycleSec"] = params.autonomousCycleSec;
              doc["autonomousPauseSec"] = params.autonomousPauseSec;
              doc["chimAutoPercent"] = params.chimAutoPercent;
              doc["chimTimePerH"] = params.chimTimePerH;
              doc["chimBegPercent"] = params.chimBegPercent;
              doc["chimMinPercent"] = params.chimMinPercent;
              doc["usePbMode"] = params.usePbMode;
              doc["timpPbMs"] = params.timpPbMs;
              doc["routingSettlingMs"] = params.routingSettlingMs;
              doc["routingRetargetMinMs"] = params.routingRetargetMinMs;
              doc["valvePulsePeriodMs"] = params.valvePulsePeriodMs;
              doc["valvePulseMinOpenMs"] = params.valvePulseMinOpenMs;
              doc["valvePulseMaxOpenMs"] = params.valvePulseMaxOpenMs;
              JsonArray phasePower = doc["phasePowerPercent"].to<JsonArray>();
              for (uint8_t i = 0; i < RECT_POWER_COUNT; ++i) {
                phasePower.add(params.phasePowerPercent[i]);
              }
              doc["phasePowerStabilization"] =
                  params.phasePowerPercent[RECT_POWER_STABILIZATION];
              doc["phasePowerHeads"] =
                  params.phasePowerPercent[RECT_POWER_HEADS];
              doc["phasePowerBody"] =
                  params.phasePowerPercent[RECT_POWER_BODY];
              doc["phasePowerTails"] =
                  params.phasePowerPercent[RECT_POWER_TAILS];

              String json;
              serializeJson(doc, json);
              request->send(200, "application/json", json);
            });

  server.on(
      "/api/settings/rect", HTTP_POST,
      [](AsyncWebServerRequest *request) {}, NULL,
      [](AsyncWebServerRequest *request, uint8_t *data, size_t len,
         size_t index, size_t total) {
        JsonDocument doc;
        if (!deserializeRequestJsonBody(
                request, data, len, index, total, doc,
                "{\"success\":false,\"error\":\"Invalid JSON\"}")) {
          return;
        }

        JsonObject root = doc.as<JsonObject>();
        JsonObject params =
            root["params"].is<JsonObject>() ? root["params"].as<JsonObject>()
                                            : root;

        // Rectification parameters are read by the control task every tick.
        // Editing them in-place from the network task races with that reader;
        // changing reflux mode/percentages mid-run also leaves targets stale.
        if (g_state.mode != Mode::IDLE) {
          sendJsonError(request, 409,
                        "Rectification settings can only be changed in IDLE");
          return;
        }

        RectParams updated = g_settings.rectParams;
        bool fractionsUpdated = false;

        if (!params["feedstock"].isNull()) {
          int feedstock = params["feedstock"].as<int>();
          if (feedstock < 0) {
            feedstock = 0;
          }
          if (feedstock > 7) {
            feedstock = 7;
          }
          updated.feedstock = static_cast<uint8_t>(feedstock);
        }

        const bool applyFeedstockDefaults =
            params["applyFeedstockDefaults"] | false;
        if (applyFeedstockDefaults) {
          getRectFeedstockDefaults(updated.feedstock, updated.headsPercent,
                                   updated.bodyPercent, updated.tailsPercent);
          fractionsUpdated = true;
        }

        if (!params["feedVolumeL"].isNull()) {
          updated.feedVolumeL = EditableFields::normalize(
              EditableFields::Id::RECT_FEED_VOLUME_L,
              params["feedVolumeL"].as<float>());
        }
        if (!params["feedAbvPercent"].isNull()) {
          updated.feedAbvPercent = EditableFields::normalize(
              EditableFields::Id::RECT_FEED_ABV_PERCENT,
              params["feedAbvPercent"].as<float>());
        }
        if (!params["headsPercent"].isNull()) {
          updated.headsPercent = EditableFields::normalize(
              EditableFields::Id::RECT_HEADS_PERCENT,
              params["headsPercent"].as<float>());
          fractionsUpdated = true;
        }
        if (!params["bodyPercent"].isNull()) {
          updated.bodyPercent = EditableFields::normalize(
              EditableFields::Id::RECT_BODY_PERCENT,
              params["bodyPercent"].as<float>());
          fractionsUpdated = true;
        }
        if (!params["tailsPercent"].isNull()) {
          updated.tailsPercent = EditableFields::normalize(
              EditableFields::Id::RECT_TAILS_PERCENT,
              params["tailsPercent"].as<float>());
          fractionsUpdated = true;
        }
        if (!params["headsSpeedMlHKw"].isNull()) {
          updated.headsSpeedMlHKw = EditableFields::normalize(
              EditableFields::Id::RECT_HEADS_SPEED_ML_H_KW_FIELD,
              params["headsSpeedMlHKw"].as<float>());
        }
        if (!params["bodySpeedMlHKw"].isNull()) {
          updated.bodySpeedMlHKw = EditableFields::normalize(
              EditableFields::Id::RECT_BODY_SPEED_ML_H_KW,
              params["bodySpeedMlHKw"].as<float>());
        }
        if (!params["stabilizationMin"].isNull()) {
          updated.stabilizationMin = EditableFields::normalizeU16(
              EditableFields::Id::RECT_STABILIZATION_MIN,
              params["stabilizationMin"].as<uint32_t>());
        }
        if (!params["purgeMin"].isNull()) {
          updated.purgeMin = EditableFields::normalizeU16(
              EditableFields::Id::RECT_PURGE_MIN,
              params["purgeMin"].as<uint32_t>());
        }
        if (!params["baroCorrectionEnabled"].isNull()) {
          updated.baroCorrectionEnabled =
              params["baroCorrectionEnabled"].as<bool>();
        }
        if (!params["takeoffBackendType"].isNull()) {
          updated.takeoffBackendType =
              static_cast<RectTakeoffBackendType>(clampU16Range(
                  params["takeoffBackendType"].as<uint32_t>(), 0,
                  static_cast<uint32_t>(
                      RectTakeoffBackendType::VALVE_SINGLE_SWITCHED)));
        }
        if (!params["refluxMode"].isNull()) {
          updated.refluxMode = static_cast<RectRefluxMode>(clampU16Range(
              params["refluxMode"].as<uint32_t>(), 0,
              static_cast<uint32_t>(RectRefluxMode::AUTONOMOUS)));
        }
        if (!params["srRatio"].isNull()) {
          updated.srRatio =
              clampFloatRange(params["srRatio"].as<float>(), 0.0f, 20.0f);
        }
        if (!params["autonomousCycleSec"].isNull()) {
          updated.autonomousCycleSec = clampU16Range(
              params["autonomousCycleSec"].as<uint32_t>(), 1, 7200);
        }
        if (!params["autonomousPauseSec"].isNull()) {
          updated.autonomousPauseSec = clampU16Range(
              params["autonomousPauseSec"].as<uint32_t>(), 0, 7199);
        }
        if (!params["chimAutoPercent"].isNull()) {
          updated.chimAutoPercent = clampFloatRange(
              params["chimAutoPercent"].as<float>(), 0.0f, 200.0f);
        }
        if (!params["chimTimePerH"].isNull()) {
          updated.chimTimePerH = clampFloatRange(
              params["chimTimePerH"].as<float>(), -2000.0f, 2000.0f);
        }
        if (!params["chimBegPercent"].isNull()) {
          updated.chimBegPercent = clampFloatRange(
              params["chimBegPercent"].as<float>(), -100.0f, 200.0f);
        }
        if (!params["chimMinPercent"].isNull()) {
          updated.chimMinPercent = clampFloatRange(
              params["chimMinPercent"].as<float>(), 0.0f, 100.0f);
        }
        if (params["phasePowerPercent"].is<JsonArray>()) {
          JsonArray phasePower = params["phasePowerPercent"].as<JsonArray>();
          for (uint8_t i = 0; i < RECT_POWER_COUNT && i < phasePower.size();
               ++i) {
            updated.phasePowerPercent[i] = clampU8Range(
                phasePower[i].as<uint32_t>(), 1, 100);
          }
        }
        if (!params["phasePowerStabilization"].isNull()) {
          updated.phasePowerPercent[RECT_POWER_STABILIZATION] =
              clampU8Range(params["phasePowerStabilization"].as<uint32_t>(), 1,
                           100);
        }
        if (!params["phasePowerHeads"].isNull()) {
          updated.phasePowerPercent[RECT_POWER_HEADS] =
              clampU8Range(params["phasePowerHeads"].as<uint32_t>(), 1, 100);
        }
        if (!params["phasePowerBody"].isNull()) {
          updated.phasePowerPercent[RECT_POWER_BODY] =
              clampU8Range(params["phasePowerBody"].as<uint32_t>(), 1, 100);
        }
        if (!params["phasePowerTails"].isNull()) {
          updated.phasePowerPercent[RECT_POWER_TAILS] =
              clampU8Range(params["phasePowerTails"].as<uint32_t>(), 1, 100);
        }
        if (!params["usePbMode"].isNull()) {
          updated.usePbMode =
              clampU8Range(params["usePbMode"].as<uint32_t>(), 0, 3);
        }
        if (!params["timpPbMs"].isNull()) {
          const uint32_t timpPbMs = params["timpPbMs"].as<uint32_t>();
          updated.timpPbMs = timpPbMs > 600000UL ? 600000UL : timpPbMs;
        }
        if (!params["routingSettlingMs"].isNull()) {
          updated.routingSettlingMs = clampU16Range(
              params["routingSettlingMs"].as<uint32_t>(), 0, 10000);
        }
        if (!params["routingRetargetMinMs"].isNull()) {
          updated.routingRetargetMinMs = clampU16Range(
              params["routingRetargetMinMs"].as<uint32_t>(), 0, 30000);
        }
        if (!params["valvePulsePeriodMs"].isNull()) {
          updated.valvePulsePeriodMs = clampU16Range(
              params["valvePulsePeriodMs"].as<uint32_t>(), 100, 5000);
        }
        if (!params["valvePulseMinOpenMs"].isNull()) {
          updated.valvePulseMinOpenMs = clampU16Range(
              params["valvePulseMinOpenMs"].as<uint32_t>(), 0,
              updated.valvePulsePeriodMs);
        }
        if (!params["valvePulseMaxOpenMs"].isNull()) {
          updated.valvePulseMaxOpenMs = clampU16Range(
              params["valvePulseMaxOpenMs"].as<uint32_t>(),
              updated.valvePulseMinOpenMs, updated.valvePulsePeriodMs);
        }
        if (updated.autonomousPauseSec >= updated.autonomousCycleSec) {
          updated.autonomousPauseSec = updated.autonomousCycleSec - 1;
        }
        if (!RectValidationLogic::isValidSrRatioConfig(
                updated.refluxMode == RectRefluxMode::SR_RATIO,
                updated.srRatio)) {
          sendJsonError(request, 400,
                        "SR_RATIO requires srRatio greater than 0");
          return;
        }

        if (fractionsUpdated) {
          normalizeRectFractions(updated);
        }

        g_settings.rectParams = updated;
        if (!NVSManager::saveSettings(g_settings)) {
          sendJsonError(request, 500, "Failed to save settings");
          return;
        }

        JsonDocument out;
        out["success"] = true;
        out["feedstock"] = g_settings.rectParams.feedstock;
        out["feedVolumeL"] = g_settings.rectParams.feedVolumeL;
        out["feedAbvPercent"] = g_settings.rectParams.feedAbvPercent;
        out["headsPercent"] = g_settings.rectParams.headsPercent;
        out["bodyPercent"] = g_settings.rectParams.bodyPercent;
        out["tailsPercent"] = g_settings.rectParams.tailsPercent;
        out["headsSpeedMlHKw"] = g_settings.rectParams.headsSpeedMlHKw;
        out["bodySpeedMlHKw"] = g_settings.rectParams.bodySpeedMlHKw;
        out["stabilizationMin"] = g_settings.rectParams.stabilizationMin;
        out["purgeMin"] = g_settings.rectParams.purgeMin;
        out["baroCorrectionEnabled"] =
            g_settings.rectParams.baroCorrectionEnabled;
        out["takeoffBackendType"] =
            static_cast<uint8_t>(g_settings.rectParams.takeoffBackendType);
        out["refluxMode"] =
            static_cast<uint8_t>(g_settings.rectParams.refluxMode);
        out["srRatio"] = g_settings.rectParams.srRatio;
        out["autonomousCycleSec"] =
            g_settings.rectParams.autonomousCycleSec;
        out["autonomousPauseSec"] =
            g_settings.rectParams.autonomousPauseSec;
        out["chimAutoPercent"] = g_settings.rectParams.chimAutoPercent;
        out["chimTimePerH"] = g_settings.rectParams.chimTimePerH;
        out["chimBegPercent"] = g_settings.rectParams.chimBegPercent;
        out["chimMinPercent"] = g_settings.rectParams.chimMinPercent;
        out["usePbMode"] = g_settings.rectParams.usePbMode;
        out["timpPbMs"] = g_settings.rectParams.timpPbMs;
        out["routingSettlingMs"] = g_settings.rectParams.routingSettlingMs;
        out["routingRetargetMinMs"] =
            g_settings.rectParams.routingRetargetMinMs;
        out["valvePulsePeriodMs"] = g_settings.rectParams.valvePulsePeriodMs;
        out["valvePulseMinOpenMs"] = g_settings.rectParams.valvePulseMinOpenMs;
        out["valvePulseMaxOpenMs"] = g_settings.rectParams.valvePulseMaxOpenMs;
        JsonArray outPhasePower = out["phasePowerPercent"].to<JsonArray>();
        for (uint8_t i = 0; i < RECT_POWER_COUNT; ++i) {
          outPhasePower.add(g_settings.rectParams.phasePowerPercent[i]);
        }
        out["phasePowerStabilization"] =
            g_settings.rectParams.phasePowerPercent[RECT_POWER_STABILIZATION];
        out["phasePowerHeads"] =
            g_settings.rectParams.phasePowerPercent[RECT_POWER_HEADS];
        out["phasePowerBody"] =
            g_settings.rectParams.phasePowerPercent[RECT_POWER_BODY];
        out["phasePowerTails"] =
            g_settings.rectParams.phasePowerPercent[RECT_POWER_TAILS];

        String json;
        serializeJson(out, json);
        request->send(200, "application/json", json);
      });

  // Ручная ректификация
  server.on("/api/settings/manual-rect", HTTP_GET,
            [](AsyncWebServerRequest *request) {
              JsonDocument doc;
              const ManualRectSettings &settings = g_settings.manualRect;

              doc["headsPowerW"] = settings.headsPowerW;
              doc["bodyPowerW"] = settings.bodyPowerW;
              doc["tailsPowerW"] = settings.tailsPowerW;
              doc["headsSpeedMlH"] = settings.headsSpeedMlH;
              doc["bodySpeedMlH"] = settings.bodySpeedMlH;
              doc["headsTargetVolumeMl"] = settings.headsTargetVolumeMl;
              doc["bodyTargetVolumeMl"] = settings.bodyTargetVolumeMl;
              doc["tailsTargetVolumeMl"] = settings.tailsTargetVolumeMl;
              doc["fractionChangeSoundEnabled"] = settings.fractionChangeSoundEnabled;

              String json;
              serializeJson(doc, json);
              request->send(200, "application/json", json);
            });

  server.on(
      "/api/settings/manual-rect", HTTP_POST,
      [](AsyncWebServerRequest *request) {}, NULL,
      [](AsyncWebServerRequest *request, uint8_t *data, size_t len,
         size_t index, size_t total) {
        JsonDocument doc;
        if (!deserializeRequestJsonBody(
                request, data, len, index, total, doc,
                "{\"success\":false,\"error\":\"Invalid JSON\"}")) {
          return;
        }

        if (!doc["headsPowerW"].isNull()) {
          float value = doc["headsPowerW"].as<float>();
          g_settings.manualRect.headsPowerW = constrain(value, 100.0f, 10000.0f);
        }
        if (!doc["bodyPowerW"].isNull()) {
          float value = doc["bodyPowerW"].as<float>();
          g_settings.manualRect.bodyPowerW = constrain(value, 100.0f, 10000.0f);
        }
        if (!doc["tailsPowerW"].isNull()) {
          float value = doc["tailsPowerW"].as<float>();
          g_settings.manualRect.tailsPowerW = constrain(value, 100.0f, 10000.0f);
        }
        if (!doc["headsSpeedMlH"].isNull()) {
          float value = doc["headsSpeedMlH"].as<float>();
          g_settings.manualRect.headsSpeedMlH = constrain(value, 10.0f, 5000.0f);
        }
        if (!doc["bodySpeedMlH"].isNull()) {
          float value = doc["bodySpeedMlH"].as<float>();
          g_settings.manualRect.bodySpeedMlH = constrain(value, 10.0f, 5000.0f);
        }
        if (!doc["headsTargetVolumeMl"].isNull()) {
          float value = doc["headsTargetVolumeMl"].as<float>();
          g_settings.manualRect.headsTargetVolumeMl = constrain(value, 0.0f, 50000.0f);
        }
        if (!doc["bodyTargetVolumeMl"].isNull()) {
          float value = doc["bodyTargetVolumeMl"].as<float>();
          g_settings.manualRect.bodyTargetVolumeMl = constrain(value, 0.0f, 50000.0f);
        }
        if (!doc["tailsTargetVolumeMl"].isNull()) {
          float value = doc["tailsTargetVolumeMl"].as<float>();
          g_settings.manualRect.tailsTargetVolumeMl = constrain(value, 0.0f, 50000.0f);
        }
        if (!doc["fractionChangeSoundEnabled"].isNull()) {
          g_settings.manualRect.fractionChangeSoundEnabled =
              doc["fractionChangeSoundEnabled"].as<bool>();
        }

        if (!NVSManager::saveSettings(g_settings)) {
          sendJsonError(request, 500, "Failed to save settings");
          return;
        }

        sendJsonSuccess(request);
      });
}
