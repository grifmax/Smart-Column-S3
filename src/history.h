#ifndef HISTORY_H
#define HISTORY_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include "fs_compat.h"
#include <vector>

#include "control/control_stats_logic.h"

// Константы для истории
#define MAX_HISTORY_FILES 50        // Максимум файлов истории
#define MAX_HISTORY_SIZE  2097152    // Максимум 2 МБ общего размера
#define HISTORY_DIR "/history"       // Директория для хранения истории
#define TIMESERIES_INTERVAL 60       // Интервал записи временных рядов (сек)
#define MAX_TIMESERIES_POINTS 500    // Максимум точек во временном ряду

// Структуры данных для истории процессов

// Метаданные процесса
struct ProcessMetadata {
    uint32_t startTime;              // Unix timestamp начала
    uint32_t endTime;                // Unix timestamp окончания
    uint32_t duration;               // Длительность в секундах
    bool completedSuccessfully;      // Успешное завершение
    String deviceId;                 // ID устройства
};

// Информация о процессе
struct ProcessInfo {
    String type;                     // rectification, distillation, mashing, hold
    String mode;                     // auto, manual
    String profileId;                // ID профиля (если есть)
    String profile;                  // Имя профиля (если есть)
};

// Параметры процесса
struct ProcessParameters {
    uint16_t targetPower;            // Целевая мощность (Вт)
    uint16_t headVolume;             // Объём голов (мл)
    uint16_t bodyVolume;             // Объём тела (мл)
    uint16_t tailVolume;             // Объём хвостов (мл)
    uint16_t pumpSpeedHead;          // Скорость насоса для голов (мл/час)
    uint16_t pumpSpeedBody;          // Скорость насоса для тела (мл/час)
    uint16_t stabilizationTime;      // Время стабилизации (сек)
    bool wattControlEnabled;         // Watt-Control включен
    bool smartDecrementEnabled;      // Smart Decrement включен
};

// Статистика температур
struct TempMetrics {
    float min;
    float max;
    float avg;
    float final;
};

// Метрики процесса
struct ProcessMetrics {
    TempMetrics cube;                // Температура куба
    TempMetrics columnBottom;        // Температура царги снизу
    TempMetrics columnTop;           // Температура царги сверху
    TempMetrics deflegmator;         // Температура дефлегматора

    float energyUsed;                // Потреблённая энергия (кВт·ч)
    uint16_t avgPower;               // Средняя мощность (Вт)
    uint16_t peakPower;              // Пиковая мощность (Вт)

    uint16_t totalVolume;            // Общий объём отбора (мл)
    uint16_t avgSpeed;               // Средняя скорость насоса (мл/час)

    float minProcessHealth = 0.0f;
    float avgProcessHealth = 0.0f;
    float avgStabilityIndex = 0.0f;
    float minCoolingMarginC = 0.0f;
    float avgCoolingMarginC = 0.0f;
    float maxFloodRisk = 0.0f;
    float avgFloodRisk = 0.0f;
    float lastHeadsCompletionScore = 0.0f;
    float lastBodyEndScore = 0.0f;
    uint16_t takeoffAllowedSamples = 0;
    uint16_t sensorFreshnessOkSamples = 0;
    uint16_t indicatorSamples = 0;
};

// Фаза процесса
struct ProcessPhase {
    String name;                     // heating, stabilization, heads, body, tails
    uint32_t startTime;              // Unix timestamp начала
    uint32_t endTime;                // Unix timestamp окончания
    uint32_t duration;               // Длительность (сек)
    float startTemp;                 // Начальная температура
    float endTemp;                   // Конечная температура
    uint16_t volume;                 // Объём отобранный (мл)
    uint16_t avgSpeed;               // Средняя скорость насоса (мл/час)
    String reasonCode;               // Причина завершения фазы в терминах v2
    String operatorMessage;          // Дополнительное пояснение для оператора
    ControlStatsLogic::Stats control; // Агрегаты управления за фазу (1 Гц)
};

// Точка временного ряда
struct TimeseriesPoint {
    uint32_t time;                   // Unix timestamp
    float cube;                      // Температура куба
    float columnTop;                 // Температура царги сверху
    float columnBottom;              // Температура царги снизу
    float deflegmator;               // Температура дефлегматора
    uint16_t power;                  // Мощность (Вт)
    float voltage;                   // Напряжение (V)
    float current;                   // Ток (A)
    uint16_t pumpSpeed;              // Скорость насоса (мл/час)
    float processHealth = 0.0f;
    float stabilityIndex = 0.0f;
    float floodRisk = 0.0f;
    float coolingMarginC = 0.0f;
    float headsCompletionScore = 0.0f;
    float bodyEndScore = 0.0f;
    bool takeoffAllowed = false;
    bool sensorFreshnessOk = false;
};

// Предупреждение или ошибка
struct ProcessWarning {
    uint32_t time;                   // Unix timestamp
    String message;                  // Сообщение
    String severity;                 // info, warning, error
    String reasonCode;               // Safety/transition reason в терминах v2
    String operatorMessage;          // Дополнительное пояснение для оператора
};

// Результаты процесса
struct ProcessResults {
    uint16_t headsCollected;         // Собрано голов (мл)
    uint16_t bodyCollected;          // Собрано тела (мл)
    uint16_t tailsCollected;         // Собрано хвостов (мл)
    uint16_t totalCollected;         // Всего собрано (мл)
    String status;                   // completed, stopped, error
    std::vector<ProcessWarning> errors;
    std::vector<ProcessWarning> warnings;
};

struct ProcessAdvisorItem {
    String kind;
    String code;
    String tone;
    String title;
    String detail;
    String action;
    String parameterKey;
    float previousValue = 0.0f;
    float suggestedValue = 0.0f;
};

struct ProcessAdvisorSnapshot {
    String schemaVersion;
    uint32_t createdAt = 0;
    String baselineProcessId;
    String baselineProfile;
    std::vector<ProcessAdvisorItem> items;
};

// Полная структура истории процесса
struct ProcessHistory {
    String id;                       // Уникальный ID (Unix timestamp)
    String version;                  // Версия схемы/firmware
    ProcessMetadata metadata;
    ProcessInfo process;
    ProcessParameters parameters;
    ProcessMetrics metrics;
    std::vector<ProcessPhase> phases;
    std::vector<TimeseriesPoint> timeseries;
    ProcessResults results;
    ProcessAdvisorSnapshot advisorSnapshot;
    ControlStatsLogic::Stats controlStats; // Агрегаты управления за весь прогон
    String notes;                    // Заметки пользователя
};

// Краткая информация о процессе для списка
struct ProcessListItem {
    String id;
    String type;
    String mode;
    String profileId;
    String profile;
    uint32_t startTime;
    uint32_t duration;
    String status;
    bool completedSuccessfully = false;
    uint16_t totalVolume;
    String completionState;
    String completionReasonCode;
    String completionOperatorMessage;
    String lastPhaseName;
    String lastReasonCode;
    String lastOperatorMessage;
    bool safetyTrip = false;
    bool safetyAck = false;
    bool safetyReset = false;
    bool safetyRecovery = false;
    bool safetyLimited = false;
    String safetyState;
    String safetySummary;
    bool indicatorsAvailable = false;
    uint16_t indicatorSamples = 0;
    float avgProcessHealth = 0.0f;
    float minProcessHealth = 0.0f;
    float avgStabilityIndex = 0.0f;
    float minCoolingMarginC = 0.0f;
    float maxFloodRisk = 0.0f;
    float takeoffShare = 0.0f;
    float freshnessShare = 0.0f;
};

// ============================================================================
// Функции для работы с историей
// ============================================================================

// Инициализация системы истории
bool initHistory();

// Сохранение процесса в историю
bool saveProcessHistory(const ProcessHistory& history);

// Загрузка процесса из истории по ID
bool loadProcessHistory(const String& id, ProcessHistory& history);

// Обновить advisor snapshot для сохраненного процесса
bool updateProcessAdvisorSnapshot(const String& id,
                                  const ProcessAdvisorSnapshot& snapshot);

// Получение списка всех процессов
std::vector<ProcessListItem> getProcessList();

// Удаление процесса из истории
bool deleteProcess(const String& id);

// Очистка всей истории
bool clearHistory();

// Ротация файлов истории (удаление старых при превышении лимитов)
void rotateHistory(const String& protectedId = String());

// Получение количества файлов в истории
uint16_t getHistoryCount();

// Получение общего размера файлов истории
size_t getHistorySize();

// Экспорт процесса в CSV
String exportProcessToCSV(const ProcessHistory& history);

// Экспорт процесса в JSON
String exportProcessToJSON(const ProcessHistory& history);

// ============================================================================
// Вспомогательные функции для сбора метрик в реальном времени
// ============================================================================

// Класс для накопления данных процесса в реальном времени
class ProcessRecorder {
public:
    ProcessRecorder();

    // Начать запись нового процесса
    void startRecording(const String& type, const String& mode);

    // Остановить запись
    void stopRecording(bool success);

    // Добавить точку временного ряда
    void addTimeseriesPoint(const TimeseriesPoint& point);

    // Накопить 1-герцовую статистику управления (гейт по времени внутри)
    void addControlSample(const ControlStatsLogic::Sample& sample, uint32_t nowMs);

    // Установить параметры процесса
    void setParameters(const ProcessParameters& params);

    // Добавить фазу процесса
    void addPhase(ProcessPhase& phase);

    // Добавить предупреждение
    void addWarning(const String& message, const String& severity,
                    const String& reasonCode = "",
                    const String& operatorMessage = "");

    // Установить результаты
    void setResults(const ProcessResults& results);

    // Добавить заметку
    void setNotes(const String& notes);

    // Получить текущую историю
    ProcessHistory& getHistory();

    // Проверить, идёт ли запись
    bool isRecording() const { return recording; }

private:
    ProcessHistory currentHistory;
    bool recording;
    uint32_t lastTimeseriesTime;
    uint32_t lastControlSampleTime;
    uint32_t recordingStartUptimeSec;
    ControlStatsLogic::Stats runControlStats;
    ControlStatsLogic::Stats phaseControlStats;

    void calculateMetrics();
};

// Глобальный экземпляр рекордера
extern ProcessRecorder processRecorder;

#endif // HISTORY_H
