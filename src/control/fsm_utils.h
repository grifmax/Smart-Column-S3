#ifndef FSM_UTILS_H
#define FSM_UTILS_H

#include "../types.h"
#include "../config.h"

namespace FSM {
    // Вспомогательные функции, общие для всех режимов
    float clampFloat(float v, float vmin, float vmax);
    float getWaterAutoStartTempC(const Settings& settings);
    float getAtmosphereHpa(const SystemState& state);
    float pressureAdjustedCubeTemp(float baseTempC, const SystemState& state,
                                   bool baroCorrectionEnabled = true);
    float estimateChargeAbvPercent(const SystemState& state);
    uint16_t getConfiguredHeaterPowerWatts(const Settings& settings);

// Верхняя граница разогрева куба: t = V*c*dT/(P*eta) с полуторакратным
// запасом. Считается от объёма загрузки и паспортной мощности, а не
// берётся константой: 37 л и 100 л при 3 кВт отличаются втрое.
uint32_t heatingTimeoutMs(const Settings& settings);
    float getConfiguredHeaterPowerKw(uint16_t heaterPowerW);
    float getConfiguredHeaterPowerKw(const Settings& settings);
    float getRectificationColumnCapacityFactor(uint16_t columnHeightMm, float packingCoeff);
    float getRectificationColumnCapacityFactor(const Settings& settings);
    float getRectificationTakeoffRateMlH(
        uint16_t heaterPowerW,
        uint16_t columnHeightMm,
        float packingCoeff,
        float speedMlHKw
    );
    float getRectificationTakeoffRateMlH(const Settings& settings, float speedMlHKw);
    float getRectificationDirectTakeoffSpeedMlH(const Settings& settings, RectPhase phase);
    uint16_t applyFullHeatPower(const Settings& settings);
    uint8_t getProcessHeaterPower(const SystemState& state, const Settings& settings, uint8_t fallbackPercent, bool allowPressureControl = true);
    uint16_t applyProcessHeaterPower(const SystemState& state, const Settings& settings, uint8_t fallbackPercent, bool allowPressureControl = true);
    bool shouldRunBoosterHeater(const SystemState& state, const Settings& settings, bool heatingPhase);
    void applyBoosterHeater(const SystemState& state, const Settings& settings, bool heatingPhase);
    
    // Глобальные переменные состояния фаз (остаются в fsm.cpp, но доступны через геттеры/сеттеры)
    uint32_t getPhaseStartTime();
    void setPhaseStartTime(uint32_t time);
    float getPhaseStartVolumeMl();
    void setPhaseStartVolumeMl(float volume);
}

#endif
