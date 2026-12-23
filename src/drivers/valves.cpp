/**
 * Smart-Column S3 - Драйвер клапанов и фракционника
 *
 * - Электроклапаны 12V NC через MOSFET (вода, головы, УНО)
 * - Клапан старт-стоп с ШИМ управлением
 * - Сервопривод MG996R для фракционника (5 позиций)
 */

#include "valves.h"
#include <ESP32Servo.h>

#include "control/cooling_pwm_logic.h"
#include "control/product_route_logic.h"

// =============================================================================
// ГЛОБАЛЬНЫЕ ОБЪЕКТЫ
// =============================================================================

static Servo fractionatorServo;

// =============================================================================
// ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ
// =============================================================================

// Состояние клапанов
static bool valveWater = false;
static bool valveHeads = false;
static bool valveBody = false;
static bool valveTails = false;
static bool valveUno = false;
static uint8_t valveStartStopDuty = 0;   // уровень удержания, 0..255
static uint32_t valveStartStopPullMs = 0;  // до этого момента катушка на 100 %
static bool valveStartStopOutput = false;

static bool isDemoHardwareSuppressed();

constexpr uint8_t VALVE_NO_MASK_BIT_START_STOP = 5;

static bool isStartStopNormallyOpen() {
    const uint8_t bit = static_cast<uint8_t>(1U << VALVE_NO_MASK_BIT_START_STOP);
    return (g_settings.valves.normallyOpenMask & bit) != 0;
}

static void applyStartStopOutput(bool on) {
    valveStartStopOutput = on;
    if (isDemoHardwareSuppressed()) {
        return;
    }
    // Клапан либо полностью открыт, либо полностью закрыт: промежуточных
    // уровней у соленоида нет, скважность задаётся временем цикла.
    const bool level = (on != isStartStopNormallyOpen());
    ledcWrite(LEDC_CHANNEL_VALVE, level ? 255 : 0);
}

struct ValvePulseState {
    bool active = false;
    uint32_t startedAt = 0;
    uint32_t durationMs = 0;
};
static ValvePulseState g_valvePulses[5];

// Фракционник
static bool fractionatorEnabled = false;
static Fraction currentFraction = Fraction::HEADS;
static uint8_t currentAngle = FRACTION_ANGLE_HEADS;
static uint8_t fractionAngles[FRACTION_COUNT] = {
    FRACTION_ANGLE_HEADS,
    FRACTION_ANGLE_SUBHEADS,
    FRACTION_ANGLE_BODY,
    FRACTION_ANGLE_PRETAILS,
    FRACTION_ANGLE_TAILS
};

// ARCH-3 fix: неблокирующий автомат плавного движения серво
struct ServoMove {
    bool active = false;
    uint8_t targetAngle = 0;
    uint8_t startAngle = 0;
    uint32_t startTime = 0;
    uint32_t totalMs = 0;   // общее время движения
};
static ServoMove g_servoMove;

static bool isDemoHardwareSuppressed() {
    return g_settings.demoMode;
}

static bool isDiscreteValvePinAvailable(int pin) {
    return pin >= 0;
}

// Тип клапана: установленный бит — нормально открытый (НО). Такой клапан
// открыт без питания, поэтому логическое "открыт" для него означает низкий
// уровень на пине, а "закрыт" — запитанную катушку. Нормально закрытый (НЗ)
// работает наоборот.
static bool isValveNormallyOpen(Valves::ValveId valve) {
    const uint8_t bit = static_cast<uint8_t>(1U << static_cast<uint8_t>(valve));
    return (g_settings.valves.normallyOpenMask & bit) != 0;
}

static void writeValvePin(int pin, bool open, bool normallyOpen) {
    digitalWrite(pin, (open != normallyOpen) ? HIGH : LOW);
}

static size_t getValvePulseIndex(Valves::ValveId valve) {
    return static_cast<size_t>(valve);
}

static void clearValvePulse(Valves::ValveId valve) {
    ValvePulseState &pulse = g_valvePulses[getValvePulseIndex(valve)];
    pulse.active = false;
    pulse.startedAt = 0;
    pulse.durationMs = 0;
}

static void cancelValvePulse(Valves::ValveId valve) {
    ValvePulseState &pulse = g_valvePulses[getValvePulseIndex(valve)];
    if (!pulse.active) return;
    clearValvePulse(valve);
}

static void applyWaterState(bool open, bool force = false) {
    // Повторная запись того же состояния — это лишнее переключение катушки
    // на каждом тике цикла: гул, нагрев и помеха по питанию.
    if (!force && valveWater == open) return;
    valveWater = open;
    if (isDemoHardwareSuppressed()) {
        return;
    }
    writeValvePin(PIN_VALVE_WATER, open, isValveNormallyOpen(Valves::ValveId::WATER));
}

static void applyHeadsState(bool open, bool force = false) {
    if (!force && valveHeads == open) return;
    valveHeads = open;
    if (isDemoHardwareSuppressed()) {
        return;
    }
    writeValvePin(PIN_VALVE_HEADS, open, isValveNormallyOpen(Valves::ValveId::HEADS));
}

static void applyBodyState(bool open, bool force = false) {
    if (!force && valveBody == open) return;
    valveBody = open;
    if (isDemoHardwareSuppressed()) {
        return;
    }
    if (!isDiscreteValvePinAvailable(PIN_VALVE_BODY)) {
        valveBody = false;
        return;
    }
    writeValvePin(PIN_VALVE_BODY, open, isValveNormallyOpen(Valves::ValveId::BODY));
}

static void applyTailsState(bool open, bool force = false) {
    if (!force && valveTails == open) return;
    valveTails = open;
    if (isDemoHardwareSuppressed()) {
        return;
    }
    if (!isDiscreteValvePinAvailable(PIN_VALVE_TAILS)) {
        valveTails = false;
        return;
    }
    writeValvePin(PIN_VALVE_TAILS, open, isValveNormallyOpen(Valves::ValveId::TAILS));
}

static void applyUnoState(bool open, bool force = false) {
    if (!force && valveUno == open) return;
    valveUno = open;
    if (isDemoHardwareSuppressed()) {
        return;
    }
    writeValvePin(PIN_VALVE_UNO, open, isValveNormallyOpen(Valves::ValveId::UNO));
}

static void setValveState(Valves::ValveId valve, bool open, bool cancelPulse,
                          bool force = false) {
    if (cancelPulse) {
        cancelValvePulse(valve);
    }

    switch (valve) {
    case Valves::ValveId::WATER:
        applyWaterState(open, force);
        LOG_D("Valves: Water %s", open ? "OPEN" : "CLOSED");
        break;
    case Valves::ValveId::HEADS:
        applyHeadsState(open, force);
        LOG_D("Valves: Heads %s", open ? "OPEN" : "CLOSED");
        break;
    case Valves::ValveId::BODY:
        applyBodyState(open, force);
        LOG_D("Valves: Body %s", open ? "OPEN" : "CLOSED");
        break;
    case Valves::ValveId::TAILS:
        applyTailsState(open, force);
        LOG_D("Valves: Tails %s", open ? "OPEN" : "CLOSED");
        break;
    case Valves::ValveId::UNO:
        applyUnoState(open, force);
        LOG_D("Valves: UNO %s", open ? "OPEN" : "CLOSED");
        break;
    }
}

// =============================================================================
// ПУБЛИЧНЫЙ ИНТЕРФЕЙС
// =============================================================================

namespace Valves {

void init() {
    LOG_I("Valves: Initializing...");

    // Настройка пинов клапанов (активный HIGH для открытия)
    pinMode(PIN_VALVE_WATER, OUTPUT);
    pinMode(PIN_VALVE_HEADS, OUTPUT);
    if (isDiscreteValvePinAvailable(PIN_VALVE_BODY)) {
        pinMode(PIN_VALVE_BODY, OUTPUT);
    }
    if (isDiscreteValvePinAvailable(PIN_VALVE_TAILS)) {
        pinMode(PIN_VALVE_TAILS, OUTPUT);
    }
    pinMode(PIN_VALVE_UNO, OUTPUT);

    // Начальное состояние - все закрыты. Для нормально открытого клапана
    // "закрыт" означает запитанную катушку, поэтому уровень берём из полярности.
    writeValvePin(PIN_VALVE_WATER, false, isValveNormallyOpen(ValveId::WATER));
    writeValvePin(PIN_VALVE_HEADS, false, isValveNormallyOpen(ValveId::HEADS));
    if (isDiscreteValvePinAvailable(PIN_VALVE_BODY)) {
        writeValvePin(PIN_VALVE_BODY, false, isValveNormallyOpen(ValveId::BODY));
    }
    if (isDiscreteValvePinAvailable(PIN_VALVE_TAILS)) {
        writeValvePin(PIN_VALVE_TAILS, false, isValveNormallyOpen(ValveId::TAILS));
    }
    writeValvePin(PIN_VALVE_UNO, false, isValveNormallyOpen(ValveId::UNO));

    // Настройка ШИМ для клапана старт-стоп
    ledcSetup(LEDC_CHANNEL_VALVE, PWM_FREQ_VALVE, PWM_RESOLUTION);
    ledcAttachPin(PIN_VALVE_STARTSTOP, LEDC_CHANNEL_VALVE);
    ledcWrite(LEDC_CHANNEL_VALVE, 0);

    LOG_I("Valves: Init complete");
}

void configureFractionator(const FractionatorSettings& settings) {
    for (uint8_t i = 0; i < FRACTION_COUNT; ++i) {
        fractionAngles[i] = static_cast<uint8_t>(min(settings.angles[i], static_cast<uint16_t>(180)));
    }
}

void initFractionator(const FractionatorSettings& settings) {
    configureFractionator(settings);
    LOG_I("Valves: Initializing fractionator servo...");

    // Разрешить до 16 серво-каналов
    ESP32PWM::allocateTimer(0);
    ESP32PWM::allocateTimer(1);
    ESP32PWM::allocateTimer(2);
    ESP32PWM::allocateTimer(3);

    // Подключить сервопривод
    fractionatorServo.setPeriodHertz(50); // 50 Гц стандарт для серво
    fractionatorServo.attach(PIN_SERVO_FRACTION, SERVO_MIN_PULSE, SERVO_MAX_PULSE);

    // Установить в позицию "Головы"
    fractionatorServo.write(fractionAngles[static_cast<uint8_t>(Fraction::HEADS)]);
    currentFraction = Fraction::HEADS;
    currentAngle = fractionAngles[static_cast<uint8_t>(Fraction::HEADS)];
    fractionatorEnabled = true;
    g_servoMove.active = false;

    LOG_I("Valves: Fractionator ready (angle=%d)", currentAngle);
    // ARCH-3 fix: убран delay() при инициализации — серво успеет занять позицию пока проходит первый loop
}

// =========================================================================
// ОСНОВНЫЕ КЛАПАНЫ
// =========================================================================

void setWater(bool open) {
    setValveState(ValveId::WATER, open, true);
}

bool getWater() {
    return valveWater;
}

void setHeads(bool open) {
    setValveState(ValveId::HEADS, open, true);
}

bool getHeads() {
    return valveHeads;
}

void setBody(bool open) {
    setValveState(ValveId::BODY, open, true);
}

bool getBody() {
    return valveBody;
}

void setTails(bool open) {
    setValveState(ValveId::TAILS, open, true);
}

bool getTails() {
    return valveTails;
}

void setUno(bool open) {
    setValveState(ValveId::UNO, open, true);
}

bool getUno() {
    return valveUno;
}

bool hasHeadsValve() {
    return isDiscreteValvePinAvailable(PIN_VALVE_HEADS);
}

bool hasBodyValve() {
    return isDiscreteValvePinAvailable(PIN_VALVE_BODY);
}

bool hasTailsValve() {
    return isDiscreteValvePinAvailable(PIN_VALVE_TAILS);
}

bool hasUnoValve() {
    return isDiscreteValvePinAvailable(PIN_VALVE_UNO);
}

bool isProductValveAvailable(RectTakeoffFraction fraction) {
    switch (fraction) {
    case RectTakeoffFraction::HEADS:
        return hasHeadsValve();
    case RectTakeoffFraction::BODY:
        return hasBodyValve();
    case RectTakeoffFraction::TAILS:
        return hasTailsValve();
    case RectTakeoffFraction::NONE:
    default:
        return false;
    }
}

bool isWaterOpen() { return valveWater; }

bool isAnyTakeoffValveOpen() {
    return valveHeads || valveBody || valveTails || valveUno;
}

void closeProductValves() {
    setValveState(ValveId::HEADS, false, true);
    setValveState(ValveId::BODY, false, true);
    setValveState(ValveId::TAILS, false, true);
}

void setProductValve(RectTakeoffFraction fraction, bool open) {
    RectTakeoffFraction accepted =
        open ? fraction : RectTakeoffFraction::NONE;
    if (accepted != RectTakeoffFraction::NONE &&
        !isProductValveAvailable(accepted)) {
        accepted = RectTakeoffFraction::NONE;
    }

    ProductRouteLogic::Valve target = ProductRouteLogic::Valve::NONE;
    switch (accepted) {
    case RectTakeoffFraction::HEADS:
        target = ProductRouteLogic::Valve::HEADS;
        break;
    case RectTakeoffFraction::BODY:
        target = ProductRouteLogic::Valve::BODY;
        break;
    case RectTakeoffFraction::TAILS:
        target = ProductRouteLogic::Valve::TAILS;
        break;
    case RectTakeoffFraction::NONE:
    default:
        break;
    }

    const ProductRouteLogic::Active active{valveHeads, valveBody, valveTails};
    const ProductRouteLogic::Plan plan = ProductRouteLogic::plan(active, target);
    for (uint8_t i = 0; i < plan.closeCount; ++i) {
        switch (plan.close[i]) {
        case ProductRouteLogic::Valve::HEADS:
            setValveState(ValveId::HEADS, false, true);
            break;
        case ProductRouteLogic::Valve::BODY:
            setValveState(ValveId::BODY, false, true);
            break;
        case ProductRouteLogic::Valve::TAILS:
            setValveState(ValveId::TAILS, false, true);
            break;
        case ProductRouteLogic::Valve::NONE:
        default:
            break;
        }
    }
    switch (plan.open) {
    case ProductRouteLogic::Valve::HEADS:
        setValveState(ValveId::HEADS, true, true);
        break;
    case ProductRouteLogic::Valve::BODY:
        setValveState(ValveId::BODY, true, true);
        break;
    case ProductRouteLogic::Valve::TAILS:
        setValveState(ValveId::TAILS, true, true);
        break;
    case ProductRouteLogic::Valve::NONE:
    default:
        break;
    }
    // The target was already open: setValveState() was not called for it, so
    // cancel a service pulse explicitly without writing any pin. The old
    // unconditional close/open also cancelled it, but generated two edges.
    if (ProductRouteLogic::isOpen(active, target)) {
        switch (target) {
        case ProductRouteLogic::Valve::HEADS:
            cancelValvePulse(ValveId::HEADS);
            break;
        case ProductRouteLogic::Valve::BODY:
            cancelValvePulse(ValveId::BODY);
            break;
        case ProductRouteLogic::Valve::TAILS:
            cancelValvePulse(ValveId::TAILS);
            break;
        case ProductRouteLogic::Valve::NONE:
        default:
            break;
        }
    }
}

RectTakeoffFraction getActiveProductValve() {
    if (valveHeads) {
        return RectTakeoffFraction::HEADS;
    }
    if (valveBody) {
        return RectTakeoffFraction::BODY;
    }
    if (valveTails) {
        return RectTakeoffFraction::TAILS;
    }
    return RectTakeoffFraction::NONE;
}

void pulse(ValveId valve, uint32_t durationMs) {
    if (durationMs < 100) durationMs = 100;
    if (durationMs > 10000) durationMs = 10000;

    ValvePulseState &pulseState = g_valvePulses[getValvePulseIndex(valve)];
    pulseState.active = true;
    pulseState.startedAt = millis();
    pulseState.durationMs = durationMs;

    setValveState(valve, true, false);
}

bool isPulseActive(ValveId valve) {
    return g_valvePulses[getValvePulseIndex(valve)].active;
}

uint32_t getPulseRemainingMs(ValveId valve) {
    const ValvePulseState &pulseState = g_valvePulses[getValvePulseIndex(valve)];
    if (!pulseState.active) return 0;
    const uint32_t elapsed = millis() - pulseState.startedAt;
    if (elapsed >= pulseState.durationMs) return 0;
    return pulseState.durationMs - elapsed;
}

void setStartStop(uint8_t duty) {
    valveStartStopDuty = duty;
    if (duty == 0) {
        applyStartStopOutput(false);
        LOG_D("Valves: StartStop closed");
        return;
    }
    // Открытие: сначала полное напряжение, чтобы якорь притянулся, потом
    // удержание на пониженном заполнении (меньше ток и нагрев катушки).
    applyStartStopOutput(true);
    const uint16_t pullMs = CoolingPwmLogic::clampPullMs(
        g_settings.equipment.coolingPwmPullMs);
    valveStartStopPullMs = millis() + pullMs;
    LOG_D("Valves: StartStop open, hold=%u/255", duty);
}

uint8_t getStartStop() {
    return valveStartStopDuty;
}

void refreshOutputs() {
    // Повторно выдаём текущее логическое состояние на пины. Нужно после смены
    // полярности: сама по себе маска не меняет уровень на выходе, и клапан
    // остался бы в прежнем физическом положении.
    if (isDemoHardwareSuppressed()) {
        return;
    }
    // force: после смены полярности состояние не изменилось, но уровень
    // на пине нужно выдать заново.
    applyWaterState(valveWater, true);
    applyHeadsState(valveHeads, true);
    applyBodyState(valveBody, true);
    applyTailsState(valveTails, true);
    applyUnoState(valveUno, true);
    applyStartStopOutput(valveStartStopDuty > 0);
}

void closeAllExceptWater() {
    LOG_W("Valves: Closing all valves except cooling water");
    clearValvePulse(ValveId::HEADS);
    clearValvePulse(ValveId::BODY);
    clearValvePulse(ValveId::TAILS);
    clearValvePulse(ValveId::UNO);
    setValveState(ValveId::HEADS, false, false);
    setValveState(ValveId::BODY, false, false);
    setValveState(ValveId::TAILS, false, false);
    setValveState(ValveId::UNO, false, false);
    setStartStop(0);
}

void closeAll() {
    LOG_I("Valves: Closing all valves");
    clearValvePulse(ValveId::WATER);
    clearValvePulse(ValveId::HEADS);
    clearValvePulse(ValveId::BODY);
    clearValvePulse(ValveId::TAILS);
    clearValvePulse(ValveId::UNO);
    setValveState(ValveId::WATER, false, false);
    setValveState(ValveId::HEADS, false, false);
    setValveState(ValveId::BODY, false, false);
    setValveState(ValveId::TAILS, false, false);
    setValveState(ValveId::UNO, false, false);
    setStartStop(0);
}

// =========================================================================
// ФРАКЦИОННИК
// =========================================================================

void setFraction(Fraction fraction, bool smooth) {
    if (!fractionatorEnabled) {
        LOG_E("Valves: Fractionator not initialized!");
        return;
    }

    uint8_t idx = static_cast<uint8_t>(fraction);
    if (idx >= FRACTION_COUNT) {
        LOG_E("Valves: Invalid fraction index %d", idx);
        return;
    }

    if (isDemoHardwareSuppressed()) {
        g_servoMove.active = false;
        currentFraction = fraction;
        currentAngle = fractionAngles[idx];
        return;
    }

    uint8_t targetAngle = fractionAngles[idx];

    const char* names[] = {
        FRACTION_NAME_HEADS,
        FRACTION_NAME_SUBHEADS,
        FRACTION_NAME_BODY,
        FRACTION_NAME_PRETAILS,
        FRACTION_NAME_TAILS
    };

    LOG_I("Valves: Fractionator → %s (angle=%d)", names[idx], targetAngle);

    if (smooth && abs((int)targetAngle - (int)currentAngle) > 10) {
        // ARCH-3 fix: запускаем неблокирующий движок через update()
        // Скорость: ~60° за 1 секунду
        uint8_t angleDist = (uint8_t)abs((int)targetAngle - (int)currentAngle);
        g_servoMove.active = true;
        g_servoMove.startAngle = currentAngle;
        g_servoMove.targetAngle = targetAngle;
        g_servoMove.startTime = millis();
        g_servoMove.totalMs = (uint32_t)angleDist * 1000UL / 60UL + 200UL; // +200ms запас
    } else {
        // Быстрое перемещение
        fractionatorServo.write(targetAngle);
        g_servoMove.active = false;
    }

    currentAngle = targetAngle;
    currentFraction = fraction;
}

void setFractionAngle(uint8_t angle) {
    if (!fractionatorEnabled) return;

    if (angle > 180) angle = 180;

    if (isDemoHardwareSuppressed()) {
        g_servoMove.active = false;
        currentFraction = Fraction::UNKNOWN;
        currentAngle = angle;
        return;
    }

    g_servoMove.active = false;
    fractionatorServo.write(angle);
    currentAngle = angle;
    currentFraction = Fraction::UNKNOWN;

    LOG_D("Valves: Fractionator angle set to %d", angle);
}

Fraction getCurrentFraction() {
    return currentFraction;
}

uint8_t getFractionAngle() {
    if (!g_servoMove.active || g_servoMove.totalMs == 0) {
        return currentAngle;
    }

    const uint32_t elapsed = millis() - g_servoMove.startTime;
    if (elapsed >= g_servoMove.totalMs) {
        return g_servoMove.targetAngle;
    }

    const float progress = (float)elapsed / (float)g_servoMove.totalMs;
    const int interpolated =
        (int)g_servoMove.startAngle +
        (int)(progress * (float)((int)g_servoMove.targetAngle - (int)g_servoMove.startAngle));
    if (interpolated < 0) return 0;
    if (interpolated > 180) return 180;
    return (uint8_t)interpolated;
}

bool isServoMoving() {
    return g_servoMove.active;
}

bool isFractionatorEnabled() {
    return fractionatorEnabled;
}

Fraction getNextEnabledFraction(const FractionatorSettings& settings) {
    // Начать с следующей фракции
    uint8_t current = static_cast<uint8_t>(currentFraction);
    uint8_t next = (current + 1) % FRACTION_COUNT;

    // Найти следующую активную
    for (uint8_t i = 0; i < FRACTION_COUNT; i++) {
        uint8_t idx = (next + i) % FRACTION_COUNT;
        if (settings.positionsEnabled[idx]) {
            return static_cast<Fraction>(idx);
        }
    }

    // Если ни одна не активна - вернуть текущую
    return currentFraction;
}

void nextFraction(const FractionatorSettings& settings) {
    Fraction next = getNextEnabledFraction(settings);

    if (next != currentFraction) {
        setFraction(next, true);
    } else {
        LOG_I("Valves: No next enabled fraction");
    }
}

// =========================================================================
// УНО ЦИКЛ
// =========================================================================

void updateUno(UnoParams& params) {
    if (!params.enabled) return;

    uint32_t now = millis();
    uint32_t elapsed = now - params.lastToggle;

    if (params.state) {
        // Клапан открыт - проверить время
        if (elapsed >= params.onSeconds * 1000UL) {
            setUno(false);
            params.state = false;
            params.lastToggle = now;
            LOG_D("UNO: Valve closed (cycle)");
        }
    } else {
        // Клапан закрыт - проверить время
        if (elapsed >= params.offSeconds * 1000UL) {
            setUno(true);
            params.state = true;
            params.lastToggle = now;
            LOG_D("UNO: Valve opened (cycle)");
        }
    }
}

// ARCH-3 fix: \u043d\u0435\u0431\u043b\u043e\u043a\u0438\u0440\u0443\u044e\u0449\u0435\u0435 \u043e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u0435 \u0441\u0435\u0440\u0432\u043e\u043f\u0440\u0438\u0432\u043e\u0434\u0430 (\u0432\u044b\u0437\u044b\u0432\u0430\u0442\u044c \u0438\u0437 loop \u043a\u0430\u0436\u0434\u0443\u044e \u0438\u0442\u0435\u0440\u0430\u0446\u0438\u044e)
void update() {
    if (valveStartStopOutput && valveStartStopPullMs != 0 &&
        millis() >= valveStartStopPullMs) {
        // Втягивание закончилось: переходим на удержание
        valveStartStopPullMs = 0;
        ledcWrite(LEDC_CHANNEL_VALVE, valveStartStopDuty);
    }

    for (size_t index = 0;
         index < (sizeof(g_valvePulses) / sizeof(g_valvePulses[0]));
         ++index) {
        ValvePulseState &pulseState = g_valvePulses[index];
        if (!pulseState.active) continue;

        const uint32_t elapsed = millis() - pulseState.startedAt;
        if (elapsed < pulseState.durationMs) continue;

        pulseState.active = false;
        pulseState.startedAt = 0;
        pulseState.durationMs = 0;
        setValveState(static_cast<ValveId>(index), false, false);
    }

    if (!g_servoMove.active || !fractionatorEnabled) return;

    if (isDemoHardwareSuppressed()) {
        g_servoMove.active = false;
        return;
    }

    uint32_t elapsed = millis() - g_servoMove.startTime;

    if (elapsed >= g_servoMove.totalMs) {
        // \u0414\u0432\u0438\u0436\u0435\u043d\u0438\u0435 \u0437\u0430\u0432\u0435\u0440\u0448\u0435\u043d\u043e
        fractionatorServo.write(g_servoMove.targetAngle);
        g_servoMove.active = false;
        LOG_D("Valves: Servo move done, angle=%d", g_servoMove.targetAngle);
    } else {
        // \u041b\u0438\u043d\u0435\u0439\u043d\u0430\u044f \u0438\u043d\u0442\u0435\u0440\u043f\u043e\u043b\u044f\u0446\u0438\u044f \u0443\u0433\u043b\u0430 \u0441\u0435\u0440\u0432\u043e\u043f\u0440\u0438\u0432\u043e\u0434\u0430
        float progress = (float)elapsed / (float)g_servoMove.totalMs;
        int newAngle = (int)g_servoMove.startAngle +
                       (int)(progress * (float)((int)g_servoMove.targetAngle - (int)g_servoMove.startAngle));
        fractionatorServo.write(newAngle);
    }
}

} // namespace Valves
