#include "../fsm_utils.h"
#include "../fsm.h"
#include "../rect_takeoff.h"
#include "../rect_takeoff_logic.h"
#include "../rect_progress_logic.h"
#include "../power_command_gateway.h"
#include "../../drivers/heater.h"
#include "../../drivers/valves.h"
#include "../../drivers/pump.h"
#include "../../drivers/sensors.h"
#include "../safety.h"
#include "../watt_control.h"
#include "../v2/reason_codes.h"
#include "../v2/safety_policy.h"
#include "../v2/safety_supervisor.h"
#include "../v2/status_adapter.h"
#include "../../interface/mqtt.h"
#include "../../storage/logger.h"
#include <Arduino.h>

namespace FSM {
namespace Rectification {

namespace {

static float headsTargetMl = 0.0f;
static float bodyTargetMl = 0.0f;
static float tailsTargetMl = 0.0f;
static bool bodyReferenceReady = false;
static float bodyBaseTempC = 0.0f;
static uint32_t bodyPressureConfirmStartMs = 0;
// Время разогрева считаем только тиками, пока фаза действительно идёт:
// длинная пауза на смену тары не должна съедать таймаут разогрева.
static uint32_t heatingActiveMs = 0;
static uint32_t heatingLastTickMs = 0;
static ControlV2::RectificationPressureRuntimeV2 pressureControlRuntime;
static bool pressureEmergencyStopActive = false;
static RectProgressLogic::HeadsProgressState headsProgress;
static uint32_t headsProgressLastTickMs = 0;

uint8_t getPhasePowerPercent(const RectParams& params, RectPhase phase,
                             uint8_t fallbackPercent) {
    switch (phase) {
        case RectPhase::STABILIZATION:
        case RectPhase::POST_HEADS_STABILIZATION:
        case RectPhase::PURGE:
            return params.phasePowerPercent[RECT_POWER_STABILIZATION];
        case RectPhase::HEADS:
            return params.phasePowerPercent[RECT_POWER_HEADS];
        case RectPhase::BODY:
            return params.phasePowerPercent[RECT_POWER_BODY];
        case RectPhase::TAILS:
            return params.phasePowerPercent[RECT_POWER_TAILS];
        default:
            return fallbackPercent;
    }
}

uint16_t percentToWatts(uint8_t percent, const Settings& settings) {
    const uint16_t heaterMaxW = getConfiguredHeaterPowerWatts(settings);
    return static_cast<uint16_t>(
        (static_cast<uint32_t>(heaterMaxW) * percent) / 100U);
}

uint16_t applyRectificationHeaterPower(const SystemState& state,
                                       const Settings& settings,
                                       RectPhase phase,
                                       uint8_t fallbackPercent,
                                       uint32_t now) {
    if (!settings.rectParams.pressureControlEnabled) {
        pressureControlRuntime = ControlV2::RectificationPressureRuntimeV2{};
        pressureEmergencyStopActive = false;
        return applyProcessHeaterPower(
            state, settings,
            getPhasePowerPercent(settings.rectParams, phase, fallbackPercent),
            false);
    }

    const bool wasFallback = pressureControlRuntime.fallbackActive;
    const bool wasEmergency = pressureControlRuntime.emergencyReported;
    uint8_t requestedPercent =
        getPhasePowerPercent(settings.rectParams, phase, fallbackPercent);
    if (WattControl::isOverrideActive()) {
        requestedPercent = WattControl::update(state, settings);
    }

    const ControlV2::RectificationPressurePolicyV2 policy =
        ControlV2::SafetyPolicyV2::evaluateRectificationPressurePower(
            requestedPercent, state, settings, now, pressureControlRuntime);
    pressureEmergencyStopActive = policy.emergencyStop;

    if (policy.fallbackActive && !wasFallback) {
        LOG_W("Rectification pressure control fallback: calibrated and stable pressure signal is required");
    } else if (!policy.fallbackActive && wasFallback) {
        LOG_I("Rectification pressure control resumed after stable calibrated signal");
    }

    if (policy.emergencyStop) {
        PowerCommandGateway::setHeaterPowerWatts(
            PowerCommandGateway::Owner::FSM,
            PowerCommandGateway::Reason::FSM_CONTROL, 0);
        RectTakeoff::stop();
        if (!wasEmergency) {
            pressureControlRuntime.emergencyReported = true;
            LOG_E("Rectification pressure safety limit reached: %.1f mmHg >= %.1f mmHg",
                  policy.pressureMmHg, policy.safetyLimitMmHg);
            MQTT::publishNotification(
                "Pressure safety stop",
                "Rectification heater disabled at the configured pressure safety limit",
                "error");
        }
        return 0;
    }

    pressureControlRuntime.emergencyReported = false;
    uint8_t appliedPercent = policy.appliedPowerPercent;
    const ControlV2::ActiveLimitsV2& limits =
        ControlV2::SafetySupervisorV2::getLiveLimits();
    if (limits.powerCapped && limits.maxHeaterPowerPercent < appliedPercent) {
        appliedPercent = limits.maxHeaterPowerPercent;
    }
    const uint16_t appliedWatts = percentToWatts(appliedPercent, settings);
    PowerCommandGateway::setHeaterPowerWatts(
        PowerCommandGateway::Owner::FSM,
        PowerCommandGateway::Reason::FSM_CONTROL, appliedWatts);
    return appliedWatts;
}

float getDirectTakeoffSpeedMlH(const Settings& settings, RectPhase phase) {
    return getRectificationDirectTakeoffSpeedMlH(settings, phase);
}

float getCurrentTakeoffTotalVolumeMl(const SystemState& state,
                                     const Settings& settings) {
    if (settings.rectParams.takeoffBackendType == RectTakeoffBackendType::PUMP) {
        return state.pump.totalVolumeMl;
    }
    return RectTakeoff::getFeedback().sessionVolumeMl;
}

static_assert(static_cast<uint8_t>(RectRefluxMode::ML_H) == 0 &&
              static_cast<uint8_t>(RectRefluxMode::SR_RATIO) == 1 &&
              static_cast<uint8_t>(RectRefluxMode::AUTONOMOUS) == 2,
              "RectRefluxMode mapping changed");
static_assert(RECT_SR_CONTROL_CYCLE_SEC > 0 &&
              RECT_SR_CONTROL_CYCLE_SEC <= UINT32_MAX / 1000UL,
              "invalid takeoff control cycle");

bool isTakeoffWindowOpen(const RectParams& params, uint32_t elapsedMs,
                         uint32_t* cycleMsOut = nullptr,
                         uint32_t* openMsOut = nullptr) {
    return RectTakeoffLogic::isTakeoffWindowOpen(
        static_cast<uint8_t>(params.refluxMode), params.srRatio,
        params.autonomousCycleSec, params.autonomousPauseSec, elapsedMs,
        RECT_SR_CONTROL_CYCLE_SEC, cycleMsOut, openMsOut);
}
RectTakeoffCommand buildTakeoffCommand(const Settings& settings,
                                       RectTakeoffFraction fraction,
                                       float equivalentRateMlH,
                                       uint32_t elapsedMs) {
    RectTakeoffCommand command;
    command.backendType = settings.rectParams.takeoffBackendType;
    command.fraction = fraction;
    command.requestedEquivalentRateMlH =
        equivalentRateMlH > 0.0f ? equivalentRateMlH : 0.0f;
    const float pumpMaxRateMlH = Pump::getMaxSpeedMlH();
    command.rateLimited =
        command.backendType == RectTakeoffBackendType::PUMP &&
        command.requestedEquivalentRateMlH > pumpMaxRateMlH;
    command.equivalentRateMlH = command.rateLimited
        ? pumpMaxRateMlH
        : command.requestedEquivalentRateMlH;
    // Ограничение — это молчаливая потеря подачи: оператор видит заданную
    // скорость, а насос идёт на пределе. Пишем один раз на переход.
    static bool rateLimitLogged = false;
    if (command.rateLimited != rateLimitLogged) {
        rateLimitLogged = command.rateLimited;
        if (command.rateLimited) {
            LOG_W("Отбор: задано %.0f мл/ч, насос ограничен %.0f мл/ч (предел %.0f имп/с)",
                  command.requestedEquivalentRateMlH, pumpMaxRateMlH,
                  static_cast<float>(PUMP_MAX_SPEED));
        }
    }
    command.enabled = command.equivalentRateMlH > 0.0f;
    command.periodicTakeoff =
        settings.rectParams.refluxMode != RectRefluxMode::ML_H;
    command.periodicTakeoffActive =
        !command.periodicTakeoff ||
        isTakeoffWindowOpen(settings.rectParams, elapsedMs, &command.periodicCycleMs,
                            &command.periodicOpenMs);
    command.fullReflux = RectTakeoffLogic::shouldUseFullReflux(
        command.enabled, command.periodicTakeoff,
        command.periodicTakeoffActive);
    return command;
}

float applyChimCompensation(float baseSpeedMlH, const SystemState& state,
                            const Settings& settings, uint32_t elapsedMs) {
    if (baseSpeedMlH <= 0.0f) {
        return 0.0f;
    }

    const RectParams& params = settings.rectParams;
    const bool chimEnabled =
        fabsf(params.chimAutoPercent) > 0.001f ||
        fabsf(params.chimTimePerH) > 0.001f ||
        fabsf(params.chimBegPercent) > 0.001f;
    if (!chimEnabled || !bodyReferenceReady ||
        !state.temps.valid[TEMP_COLUMN_TOP]) {
        return baseSpeedMlH;
    }

    const float deltaTempC = state.temps.columnTop - bodyBaseTempC;
    const float tempCorrectionPercent = max(0.0f, deltaTempC) * params.chimAutoPercent;
    const float timeCorrectionMlH =
        (static_cast<float>(elapsedMs) / 3600000.0f) * params.chimTimePerH;
    const float adjustedPercent =
        100.0f + params.chimBegPercent - tempCorrectionPercent;

    float adjustedSpeed = baseSpeedMlH * (adjustedPercent / 100.0f);
    adjustedSpeed -= timeCorrectionMlH;

    const float minSpeed = baseSpeedMlH * (params.chimMinPercent / 100.0f);
    if (adjustedSpeed < minSpeed) {
        adjustedSpeed = minSpeed;
    }
    if (adjustedSpeed < 0.0f) {
        adjustedSpeed = 0.0f;
    }
    return adjustedSpeed;
}

bool confirmBodyEndByPressure(const SystemState& state, const Settings& settings,
                              uint32_t now) {
    if (!state.pressure.ok) {
        bodyPressureConfirmStartMs = 0;
        return false;
    }

    float workThreshold = 0.0f;
    float warnThreshold = 0.0f;
    float critThreshold = 0.0f;
    WattControl::getThresholds(workThreshold, warnThreshold, critThreshold);

    const float threshold = warnThreshold > 0.0f
        ? warnThreshold
        : settings.safety.pressureMaxMmHg;
    if (state.pressure.cube < threshold) {
        bodyPressureConfirmStartMs = 0;
        return false;
    }

    if (bodyPressureConfirmStartMs == 0) {
        bodyPressureConfirmStartMs = now;
    }

    return settings.rectParams.timpPbMs == 0 ||
           (now - bodyPressureConfirmStartMs) >= settings.rectParams.timpPbMs;
}

bool isActiveCollectionContainerLevelReached(const Settings& settings) {
    if (!settings.equipment.bodyLevelSensorEnabled) {
        return false;
    }

    int16_t adc = 0;
    float voltage = 0.0f;
    if (!Sensors::readAds1115Channel(ADS_CHANNEL_LEVEL_BODY, adc, voltage)) {
        return false;
    }

    return settings.equipment.bodyLevelTriggerAbove
        ? voltage >= settings.equipment.bodyLevelThresholdV
        : voltage <= settings.equipment.bodyLevelThresholdV;
}

void pauseForActiveBodyContainerLevel(SystemState& state,
                                      uint8_t containerCount,
                                      float bodyCollectedMl) {
    // Единая пауза FSM: снимает нагрев и отбор, запускает компенсацию
    // таймеров фазы при последующем resume.
    ::FSM::pause(state);
    state.rectBodyContainerLevelReached = true;

    const uint8_t activeContainer = state.rectBodyContainerIndex + 1;
    const bool hasNextContainer = activeContainer < containerCount;
    if (hasNextContainer) {
        ++state.rectBodyContainerIndex;
        state.rectBodyContainerVolumeMl = 0.0f;
        state.rectBodyContainerStartVolumeMl = bodyCollectedMl;
    }
    const uint8_t targetContainer = state.rectBodyContainerIndex + 1;
    const String message =
        hasNextContainer
            ? String("Датчик уровня сработал в ёмкости ") + activeContainer +
                  " из " + containerCount + ". Установите ёмкость " +
                  targetContainer + " и перенесите датчик; отбор продолжится после снятия сигнала"
            : String("Датчик уровня сработал в последней ёмкости ") +
                  activeContainer + " из " + containerCount +
                  ". Смените тару/перенесите датчик и дождитесь снятия сигнала";
    MQTT::publishNotification("Уровень активной ёмкости тела",
                              message.c_str(), "warning");
    LOG_W("Rectification BODY active container %u/%u level sensor reached; takeoff paused",
          activeContainer, containerCount);
}

void pauseForHeadsContainerLevel(SystemState& state) {
    ::FSM::pause(state);
    state.rectHeadsContainerLevelReached = true;
    MQTT::publishNotification(
        "Уровень ёмкости голов",
        "Датчик уровня сработал в текущей ёмкости голов. Смените тару/перенесите датчик и дождитесь снятия сигнала",
        "warning");
    LOG_W("Rectification HEADS active container level sensor reached; takeoff paused");
}

void calculateTargets(const SystemState& state, const Settings& settings) {
    float volumeL = settings.rectParams.feedVolumeL;
    if (volumeL <= 0.1f) {
        volumeL = settings.equipment.cubeVolumeL;
    }
    volumeL = clampFloat(volumeL, 1.0f, 250.0f);

    float abv = settings.rectParams.feedAbvPercent;
    if (abv <= 0.0f || abv >= 100.0f) {
        abv = estimateChargeAbvPercent(state);
    }
    abv = clampFloat(abv, 1.0f, 96.0f);

    float headsPct = clampFloat(settings.rectParams.headsPercent, 0.0f, 40.0f);
    float bodyPct = clampFloat(settings.rectParams.bodyPercent, 0.0f, 100.0f);
    float tailsPct = clampFloat(settings.rectParams.tailsPercent, 0.0f, 100.0f);

    const float aaMl = volumeL * 1000.0f * (abv / 100.0f);
    headsTargetMl = aaMl * (headsPct / 100.0f);
    bodyTargetMl = aaMl * (bodyPct / 100.0f);
    tailsTargetMl = aaMl * (tailsPct / 100.0f);

    if (headsTargetMl < 10.0f) {
        headsTargetMl = 10.0f;
    }
}

} // namespace

void getTargets(float& heads, float& body, float& tails) {
    heads = headsTargetMl;
    body = bodyTargetMl;
    tails = tailsTargetMl;
}

void restoreTargets(float heads, float body, float tails) {
    if (!isfinite(heads) || !isfinite(body) || !isfinite(tails) ||
        heads < 0.0f || body < 0.0f || tails < 0.0f) {
        return;
    }
    headsTargetMl = heads;
    bodyTargetMl = body;
    tailsTargetMl = tails;
}

void initSession(SystemState& state, const Settings& settings) {
    headsTargetMl = 0.0f;
    bodyTargetMl = 0.0f;
    tailsTargetMl = 0.0f;
    bodyReferenceReady = false;
    bodyBaseTempC = 0.0f;
    bodyPressureConfirmStartMs = 0;
    heatingActiveMs = 0;
    heatingLastTickMs = 0;
    pressureControlRuntime = ControlV2::RectificationPressureRuntimeV2{};
    pressureEmergencyStopActive = false;
    headsProgress = RectProgressLogic::HeadsProgressState{};
    headsProgressLastTickMs = 0;
    state.rectBodyContainerIndex = 0;
    state.rectBodyContainerVolumeMl = 0.0f;
    state.rectBodyContainerStartVolumeMl = 0.0f;
    state.rectBodyContainerLevelReached = false;
    state.rectHeadsContainerLevelReached = false;
    state.rectBodyContainerChangePending = false;
    calculateTargets(state, settings);
    RectTakeoff::beginSession(settings);
}

bool confirmContainerChange(SystemState& state, const Settings& settings) {
    if (state.mode != Mode::RECTIFICATION || !state.paused) {
        return false;
    }

    const bool levelLatchActive = state.rectBodyContainerLevelReached ||
                                  state.rectHeadsContainerLevelReached;
    if (!levelLatchActive && !state.rectBodyContainerChangePending) {
        return false;
    }

    // The same sensor is moved to the newly installed collection container.
    // Continuing while it is still asserted would immediately reopen takeoff
    // against a full container, so leave the pause and the overlay in place.
    if (levelLatchActive && isActiveCollectionContainerLevelReached(settings)) {
        return false;
    }

    state.rectBodyContainerLevelReached = false;
    state.rectHeadsContainerLevelReached = false;
    state.rectBodyContainerChangePending = false;
    return true;
}

void update(SystemState& state, const Settings& settings) {
    const uint32_t now = millis();
    const uint32_t startTime = getPhaseStartTime();
    const uint32_t elapsed = now - startTime;
    const ControlV2::ActiveLimitsV2& liveLimits =
        ControlV2::SafetySupervisorV2::getLiveLimits();

    switch (state.rectPhase) {
        case RectPhase::HEATING:
            applyBoosterHeater(state, settings, true);
            applyFullHeatPower(settings);
            // Защита от бесконечного разогрева: недолив, отказ датчика низа
            // колонны или пробитый симистор не должны греть куб часами.
            {
                const uint32_t heatingDt =
                    heatingLastTickMs == 0 ? 0 : now - heatingLastTickMs;
                heatingLastTickMs = now;
                if (heatingDt > 0 && heatingDt < 5000UL) {
                    heatingActiveMs += heatingDt;
                }
                const uint32_t heatingLimit = heatingTimeoutMs(settings);
                if (heatingActiveMs > heatingLimit) {
                    char message[128];
                    snprintf(message, sizeof(message),
                             "Таймаут %lu мин: проверьте уровень над ТЭНом и датчик низа колонны",
                             static_cast<unsigned long>(heatingLimit / 60000UL));
                    LOG_E("FSM: heating timeout after %lu ms", static_cast<unsigned long>(heatingActiveMs));
                    Safety::raiseAlarm(state, AlarmType::OVERHEAT,
                                       AlarmLevel::CRITICAL, message);
                    return;
                }
            }
            if (state.temps.cube >= getWaterAutoStartTempC(settings)) {
                PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                    PowerCommandGateway::Reason::FSM_CONTROL,
                    PowerCommandGateway::Valve::WATER, true);
            }
            if (state.temps.valid[TEMP_COLUMN_BOTTOM] &&
                state.temps.columnBottom > 72.0f) {
                LOG_I("FSM: HEATING -> STABILIZATION");
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION,
                    static_cast<uint16_t>(RectPhase::HEATING),
                    static_cast<uint16_t>(RectPhase::STABILIZATION),
                    ControlV2::ReasonCodeV2::RC_HEATING_COMPLETE);
                state.rectPhase = RectPhase::STABILIZATION;
                setPhaseStartTime(now);
                setPhaseStartVolumeMl(
                    getCurrentTakeoffTotalVolumeMl(state, settings));
                bodyReferenceReady = false;
                bodyPressureConfirmStartMs = 0;
                MQTT::publishNotification(
                    "Р¤Р°Р·Р°: РЎС‚Р°Р±РёР»РёР·Р°С†РёСЏ",
                    "Р Р°Р·РѕРіСЂРµРІ Р·Р°РІРµСЂС€С‘РЅ, РЅР°С‡Р°С‚Р° СЃС‚Р°Р±РёР»РёР·Р°С†РёСЏ РєРѕР»РѕРЅРЅС‹",
                    "info");
            }
            break;

        case RectPhase::STABILIZATION:
            applyBoosterHeater(state, settings, false);
            RectTakeoff::stop();
            PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL,
                PowerCommandGateway::Valve::WATER, true);
            applyRectificationHeaterPower(
                state, settings, RectPhase::STABILIZATION, 70, now);
            if (pressureEmergencyStopActive) break;
            if (!liveLimits.phaseAdvanceBlocked &&
                elapsed > settings.rectParams.stabilizationMin * 60 * 1000UL) {
                RectPhase resumeTarget = RectPhase::HEADS;
                const bool recoveryActive = state.rectResume.active;
                if (recoveryActive) {
                    switch (state.rectResume.targetPhase) {
                        case RectPhase::HEADS:
                            resumeTarget = RectPhase::HEADS;
                            break;
                        case RectPhase::BODY:
                            resumeTarget =
                                state.rectResume.extraHeadsTargetMl >
                                        state.rectResume.extraHeadsCollectedMl
                                    ? RectPhase::HEADS
                                    : RectPhase::BODY;
                            break;
                        case RectPhase::TAILS:
                            resumeTarget = RectPhase::TAILS;
                            break;
                        case RectPhase::POST_HEADS_STABILIZATION:
                            resumeTarget = RectPhase::POST_HEADS_STABILIZATION;
                            break;
                        case RectPhase::PURGE:
                            resumeTarget = RectPhase::PURGE;
                            break;
                        default:
                            resumeTarget = RectPhase::HEADS;
                            break;
                    }
                }
                LOG_I("FSM: STABILIZATION -> phase %u after recovery",
                      static_cast<unsigned>(resumeTarget));
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION,
                    static_cast<uint16_t>(RectPhase::STABILIZATION),
                    static_cast<uint16_t>(resumeTarget),
                    ControlV2::ReasonCodeV2::RC_STABILIZATION_TIMER_OK);
                state.rectPhase = resumeTarget;
                setPhaseStartTime(now);
                const float totalVolume =
                    getCurrentTakeoffTotalVolumeMl(state, settings);
                if (resumeTarget == RectPhase::HEADS) {
                    const float headsAlreadyCollected =
                        recoveryActive &&
                                state.rectResume.targetPhase == RectPhase::BODY
                            ? state.rectResume.extraHeadsCollectedMl
                            : state.stats.headsVolume;
                    setPhaseStartVolumeMl(totalVolume - headsAlreadyCollected);
                    if (recoveryActive &&
                        state.rectResume.targetPhase != RectPhase::BODY) {
                        state.rectResume = RectificationResumeState{};
                    }
                } else if (resumeTarget == RectPhase::BODY) {
                    setPhaseStartVolumeMl(totalVolume - state.stats.bodyVolume);
                    bodyReferenceReady = false;
                    bodyPressureConfirmStartMs = 0;
                    SmartDecrement::reset();
                    const bool pauseForContainer =
                        recoveryActive && state.rectResume.pauseAfterTarget &&
                        state.rectBodyContainerChangePending;
                    if (!recoveryActive ||
                        state.rectResume.targetPhase != RectPhase::BODY) {
                        state.rectResume = RectificationResumeState{};
                    }
                    if (pauseForContainer) {
                        FSM::pause(state);
                    }
                } else if (resumeTarget == RectPhase::TAILS) {
                    setPhaseStartVolumeMl(totalVolume - state.stats.tailsVolume);
                    state.rectResume = RectificationResumeState{};
                } else {
                    setPhaseStartVolumeMl(totalVolume);
                    state.rectResume = RectificationResumeState{};
                }
                bodyPressureConfirmStartMs = 0;
                MQTT::publishNotification(
                    "Р¤Р°Р·Р°: РћС‚Р±РѕСЂ РіРѕР»РѕРІ",
                    "РЎС‚Р°Р±РёР»РёР·Р°С†РёСЏ Р·Р°РІРµСЂС€РµРЅР°, РЅР°С‡Р°С‚ РѕС‚Р±РѕСЂ РіРѕР»РѕРІ",
                    "info");
            }
            break;

        case RectPhase::HEADS: {
            applyBoosterHeater(state, settings, false);
            applyRectificationHeaterPower(state, settings, RectPhase::HEADS, 60, now);
            if (pressureEmergencyStopActive) break;
            const bool headsContainerLevelReached =
                isActiveCollectionContainerLevelReached(settings);
            if (state.rectHeadsContainerLevelReached) {
                if (headsContainerLevelReached) {
                    RectTakeoff::stop();
                    break;
                }
                state.rectHeadsContainerLevelReached = false;
            }
            if (headsContainerLevelReached) {
                pauseForHeadsContainerLevel(state);
                break;
            }
            const float headsSpeed = getDirectTakeoffSpeedMlH(settings, RectPhase::HEADS);
            RectTakeoff::apply(buildTakeoffCommand(
                settings, RectTakeoffFraction::HEADS, headsSpeed, elapsed));
            PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL,
                PowerCommandGateway::Valve::WATER, true);
            const float headsCollected =
                getCurrentTakeoffTotalVolumeMl(state, settings) -
                getPhaseStartVolumeMl();
            const bool recoveryHeads =
                state.rectResume.active &&
                state.rectResume.targetPhase == RectPhase::BODY &&
                state.rectResume.extraHeadsTargetMl > 0.0f;
            if (recoveryHeads) {
                state.rectResume.extraHeadsCollectedMl = headsCollected;
                state.stats.headsVolume =
                    state.rectResume.headsBeforeRecoveryMl + headsCollected;
            } else {
                state.stats.headsVolume = headsCollected;
            }
            const float activeHeadsTarget =
                recoveryHeads ? state.rectResume.extraHeadsTargetMl
                              : headsTargetMl;
            const uint32_t headsProgressDt =
                headsProgressLastTickMs == 0
                    ? 0
                    : now - headsProgressLastTickMs;
            headsProgressLastTickMs = now;
            if (RectProgressLogic::updateHeadsProgress(
                    headsProgress, headsCollected, headsProgressDt,
                    RECT_HEADS_PROGRESS_TIMEOUT_MS)) {
                LOG_E("FSM: HEADS has no volume progress for %lu ms (%.1f ml); "
                      "pausing safely",
                      static_cast<unsigned long>(headsProgress.activeMs),
                      headsCollected);
                MQTT::publishNotification(
                    "Отбор голов остановлен",
                    "Нет прироста объёма голов. Проверьте окно отбора, насос и "
                    "клапаны, затем продолжите вручную.",
                    "warning");
                FSM::pause(state);
                break;
            }
            if (activeHeadsTarget > 0.0f &&
                headsCollected >= activeHeadsTarget) {
                if (recoveryHeads) {
                    LOG_I("FSM: Recovery heads complete (%.1f/%.1f ml); returning to BODY",
                          headsCollected, activeHeadsTarget);
                    ControlV2::notePhaseTransition(
                        Mode::RECTIFICATION,
                        static_cast<uint16_t>(RectPhase::HEADS),
                        static_cast<uint16_t>(RectPhase::BODY),
                        ControlV2::ReasonCodeV2::RC_HEADS_VOLUME_REACHED);
                    state.rectPhase = RectPhase::BODY;
                    setPhaseStartTime(now);
                    setPhaseStartVolumeMl(
                        getCurrentTakeoffTotalVolumeMl(state, settings) -
                        state.stats.bodyVolume);
                    state.rectHeadsContainerLevelReached = false;
                    bodyReferenceReady = false;
                    bodyPressureConfirmStartMs = 0;
                    SmartDecrement::reset();
                    const bool pauseForContainer =
                        state.rectResume.pauseAfterTarget &&
                        state.rectBodyContainerChangePending;
                    state.rectResume.extraHeadsCollectedMl = headsCollected;
                    RectTakeoff::stop();
                    if (pauseForContainer) {
                        FSM::pause(state);
                    }
                    break;
                }
                LOG_I("FSM: HEADS -> POST_HEADS_STABILIZATION (%.0f/%.0f ml)",
                      headsCollected, activeHeadsTarget);
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION,
                    static_cast<uint16_t>(RectPhase::HEADS),
                    static_cast<uint16_t>(RectPhase::POST_HEADS_STABILIZATION),
                    ControlV2::ReasonCodeV2::RC_HEADS_VOLUME_REACHED);
                state.rectPhase = RectPhase::POST_HEADS_STABILIZATION;
                state.rectHeadsContainerLevelReached = false;
                setPhaseStartTime(now);
                RectTakeoff::stop();
                MQTT::publishNotification(
                    "Р¤Р°Р·Р°: РЎС‚Р°Р±РёР»РёР·Р°С†РёСЏ РїРѕСЃР»Рµ РіРѕР»РѕРІ",
                    "РћС‚Р±РѕСЂ РіРѕР»РѕРІ Р·Р°РІРµСЂС€С‘РЅ, СЃС‚Р°Р±РёР»РёР·Р°С†РёСЏ РїРµСЂРµРґ РѕС‚Р±РѕСЂРѕРј С‚РµР»Р°",
                    "info");
            }
            break;
        }

        case RectPhase::POST_HEADS_STABILIZATION:
            applyBoosterHeater(state, settings, false);
            RectTakeoff::stop();
            PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL,
                PowerCommandGateway::Valve::WATER, true);
            applyRectificationHeaterPower(
                state, settings, RectPhase::STABILIZATION, 65, now);
            if (pressureEmergencyStopActive) break;
            if (!liveLimits.phaseAdvanceBlocked && elapsed > 5 * 60 * 1000UL) {
                LOG_I("FSM: POST_HEADS_STABILIZATION -> PURGE");
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION,
                    static_cast<uint16_t>(RectPhase::POST_HEADS_STABILIZATION),
                    static_cast<uint16_t>(RectPhase::PURGE),
                    ControlV2::ReasonCodeV2::RC_POST_HEADS_STABILIZATION_COMPLETE);
                state.rectPhase = RectPhase::PURGE;
                setPhaseStartTime(now);
            }
            break;

        case RectPhase::PURGE:
            applyBoosterHeater(state, settings, false);
            RectTakeoff::stop();
            // Только продуктовые клапаны. closeAllValves закрывал и воду,
            // а следующая строка открывала её обратно — на каждом тике
            // цикла, то есть соленоид воды трещал всю продувку.
            PowerCommandGateway::closeProductRoutes(
                PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL);
            PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL,
                PowerCommandGateway::Valve::WATER, true);
            applyRectificationHeaterPower(
                state, settings, RectPhase::STABILIZATION, 65, now);
            if (pressureEmergencyStopActive) break;
            if (!liveLimits.phaseAdvanceBlocked &&
                elapsed > settings.rectParams.purgeMin * 60 * 1000UL) {
                LOG_I("FSM: PURGE -> BODY");
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION, static_cast<uint16_t>(RectPhase::PURGE),
                    static_cast<uint16_t>(RectPhase::BODY),
                    ControlV2::ReasonCodeV2::RC_PURGE_COMPLETE);
                state.rectPhase = RectPhase::BODY;
                setPhaseStartTime(now);
                setPhaseStartVolumeMl(
                    getCurrentTakeoffTotalVolumeMl(state, settings));
                bodyReferenceReady = false;
                bodyPressureConfirmStartMs = 0;
                SmartDecrement::reset();
                MQTT::publishNotification(
                    "Р¤Р°Р·Р°: РћС‚Р±РѕСЂ С‚РµР»Р°",
                    "РџСЂРѕРґСѓРІРєР° Р·Р°РІРµСЂС€РµРЅР°, РЅР°С‡Р°С‚ РѕС‚Р±РѕСЂ С‚РµР»Р° (РѕСЃРЅРѕРІРЅРѕР№ РїСЂРѕРґСѓРєС‚)",
                    "success");
            }
            break;

        case RectPhase::BODY: {
            applyBoosterHeater(state, settings, false);
            PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL,
                PowerCommandGateway::Valve::WATER, true);
            applyRectificationHeaterPower(state, settings, RectPhase::BODY, 60, now);
            if (pressureEmergencyStopActive) break;

            if (!bodyReferenceReady && state.temps.valid[TEMP_COLUMN_TOP]) {
                bodyBaseTempC = state.temps.columnTop;
                bodyReferenceReady = true;
                if (settings.rectParams.usePbMode == 0) {
                    SmartDecrement::init(bodyBaseTempC);
                }
            }

            const float bodyCollected =
                getCurrentTakeoffTotalVolumeMl(state, settings) -
                getPhaseStartVolumeMl();
            state.stats.bodyVolume = bodyCollected;
            const uint8_t containerCount =
                constrain(settings.rectParams.bodyContainerCount, 1, 8);
            const float perContainerTarget = bodyTargetMl /
                static_cast<float>(containerCount);
            state.rectBodyContainerVolumeMl = max(
                0.0f, bodyCollected - state.rectBodyContainerStartVolumeMl);

            const bool activeContainerLevelReached =
                isActiveCollectionContainerLevelReached(settings);
            if (state.rectBodyContainerLevelReached) {
                // The signal belongs to the container currently installed by
                // the operator. Do not restart takeoff until it is clear.
                if (activeContainerLevelReached) {
                    RectTakeoff::stop();
                    break;
                }
                state.rectBodyContainerLevelReached = false;
            }
            if (activeContainerLevelReached) {
                pauseForActiveBodyContainerLevel(state, containerCount,
                                                 bodyCollected);
                break;
            }

            if (containerCount > 1 &&
                state.rectBodyContainerIndex + 1 < containerCount &&
                state.rectBodyContainerVolumeMl >= perContainerTarget) {
                // Ditto: use FSM pause so heater is removed and phase timers
                // are shifted by the whole container-change wait on resume.
                ::FSM::pause(state);
                ++state.rectBodyContainerIndex;
                state.rectBodyContainerVolumeMl = 0.0f;
                state.rectBodyContainerStartVolumeMl = bodyCollected;
                state.rectBodyContainerChangePending = true;
                const String containerMessage =
                    String("Установите ёмкость ") +
                    String(state.rectBodyContainerIndex + 1) + " из " +
                    String(containerCount) + " и нажмите Продолжить";
                MQTT::publishNotification("Смена ёмкости тела",
                                          containerMessage.c_str(), "warning");
                LOG_I("Rectification BODY container %u/%u completed; takeoff paused",
                      state.rectBodyContainerIndex, containerCount);
                break;
            }

            ControlV2::ReasonCodeV2 bodyExitReason =
                ControlV2::ReasonCodeV2::NONE;
            if (bodyTargetMl > 0.0f && bodyCollected >= bodyTargetMl) {
                bodyExitReason =
                    ControlV2::ReasonCodeV2::RC_BODY_TARGET_VOLUME_REACHED;
            } else {
                const bool cubeThresholdReached =
                    state.temps.valid[TEMP_CUBE] &&
                    state.temps.cube >= pressureAdjustedCubeTemp(
                        RECT_CUBE_BODY_TO_TAILS_BASE_C, state,
                        settings.rectParams.baroCorrectionEnabled);

                if (settings.rectParams.usePbMode == 0) {
                    if (bodyReferenceReady &&
                        SmartDecrement::update(state, settings)) {
                        bodyExitReason =
                            ControlV2::ReasonCodeV2::RC_BODY_END_DETECTED;
                    } else if (cubeThresholdReached) {
                        bodyExitReason =
                            ControlV2::ReasonCodeV2::RC_BODY_END_DETECTED;
                    }
                } else if (settings.rectParams.usePbMode == 2) {
                    if (confirmBodyEndByPressure(state, settings, now)) {
                        bodyExitReason =
                            ControlV2::ReasonCodeV2::RC_BODY_END_DETECTED;
                    }
                } else if (settings.rectParams.usePbMode == 3) {
                    if (cubeThresholdReached &&
                        confirmBodyEndByPressure(state, settings, now)) {
                        bodyExitReason =
                            ControlV2::ReasonCodeV2::RC_BODY_END_DETECTED;
                    } else if (!cubeThresholdReached) {
                        bodyPressureConfirmStartMs = 0;
                    }
                }
            }

            if (bodyExitReason != ControlV2::ReasonCodeV2::NONE) {
                LOG_I("FSM: BODY -> TAILS");
                RectTakeoff::stop();
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION, static_cast<uint16_t>(RectPhase::BODY),
                    static_cast<uint16_t>(RectPhase::TAILS), bodyExitReason);
                state.rectPhase = RectPhase::TAILS;
                state.rectResume = RectificationResumeState{};
                setPhaseStartTime(now);
                setPhaseStartVolumeMl(
                    getCurrentTakeoffTotalVolumeMl(state, settings));
                bodyPressureConfirmStartMs = 0;
                break;
            }

            // Priority while body is collected: safety/pause is enforced by
            // the caller, then level and container switching above, then PB
            // phase completion. Only a continuing BODY phase reaches CHIM;
            // the reflux mode finally gates the corrected request in
            // buildTakeoffCommand().
            const float baseBodySpeed =
                getDirectTakeoffSpeedMlH(settings, RectPhase::BODY);
            const float requestedBodyRateMlH =
                applyChimCompensation(baseBodySpeed, state, settings, elapsed);
            RectTakeoff::apply(buildTakeoffCommand(
                settings, RectTakeoffFraction::BODY, requestedBodyRateMlH,
                elapsed));
            break;
        }

        case RectPhase::TAILS: {
            applyBoosterHeater(state, settings, false);
            applyRectificationHeaterPower(state, settings, RectPhase::TAILS, 50, now);
            if (pressureEmergencyStopActive) break;
            const float tailsSpeed =
                getDirectTakeoffSpeedMlH(settings, RectPhase::TAILS);
            RectTakeoff::apply(buildTakeoffCommand(
                settings, RectTakeoffFraction::TAILS, tailsSpeed, elapsed));
            const float tailsCollected =
                getCurrentTakeoffTotalVolumeMl(state, settings) -
                getPhaseStartVolumeMl();
            state.stats.tailsVolume = tailsCollected;
            ControlV2::ReasonCodeV2 tailsExitReason =
                ControlV2::ReasonCodeV2::NONE;
            if (tailsTargetMl > 0.0f && tailsCollected >= tailsTargetMl) {
                tailsExitReason =
                    ControlV2::ReasonCodeV2::RC_TAILS_TARGET_REACHED;
            } else if (state.temps.valid[TEMP_CUBE] &&
                       state.temps.cube >= pressureAdjustedCubeTemp(
                           RECT_CUBE_FINISH_BASE_C, state,
                           settings.rectParams.baroCorrectionEnabled)) {
                tailsExitReason =
                    ControlV2::ReasonCodeV2::RC_TAILS_TARGET_REACHED;
            }
            if (tailsExitReason != ControlV2::ReasonCodeV2::NONE) {
                LOG_I("FSM: TAILS -> FINISH");
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION,
                    static_cast<uint16_t>(RectPhase::TAILS),
                    static_cast<uint16_t>(RectPhase::FINISH), tailsExitReason);
                state.rectPhase = RectPhase::FINISH;
                setPhaseStartTime(now);
            }
            break;
        }

        case RectPhase::FINISH:
            applyBoosterHeater(state, settings, false);
            PowerCommandGateway::setHeaterPower(
                PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL, 0);
            RectTakeoff::stop();
            PowerCommandGateway::setValve(PowerCommandGateway::Owner::FSM,
                PowerCommandGateway::Reason::FSM_CONTROL,
                PowerCommandGateway::Valve::WATER, true);
            if (elapsed > 5 * 60 * 1000UL) {
                PowerCommandGateway::closeAllValves(
                    PowerCommandGateway::Owner::FSM,
                    PowerCommandGateway::Reason::FSM_CONTROL);
                ControlV2::notePhaseTransition(
                    Mode::RECTIFICATION,
                    static_cast<uint16_t>(RectPhase::FINISH),
                    static_cast<uint16_t>(RectPhase::IDLE),
                    ControlV2::ReasonCodeV2::RC_FINISH_COOLDOWN_COMPLETE);
                state.rectPhase = RectPhase::IDLE;
                state.mode = Mode::IDLE;
                MQTT::publishNotification(
                    "РџСЂРѕС†РµСЃСЃ Р·Р°РІРµСЂС€С‘РЅ",
                    "РџСЂРѕС†РµСЃСЃ Р·Р°РІРµСЂС€С‘РЅ! РћС…Р»Р°Р¶РґРµРЅРёРµ РІС‹РєР»СЋС‡РµРЅРѕ.",
                    "success");
            }
            break;

        default:
            break;
    }
}

} // namespace Rectification
} // namespace FSM
