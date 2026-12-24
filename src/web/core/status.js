import {
    currentMode,
    currentPaused,
    maxHeaterPower,
    runtimeMonitorState,
    MODE_IDLE,
    MODE_RECT,
    MODE_DIST,
    MODE_MANUAL,
    MODE_MASH,
    MODE_HOLD,
    MODE_NBK,
    MODE_FERMENTATION,
    resolveMode,
    getModeLabel,
    getModeCssClass,
    setCurrentMode,
    setCurrentPaused,
    setMaxHeaterPower,
    setIsConnected
} from '../globals.js';
import { updateRuntimeStateFromStatus } from '../runtime/state.js';
import { getEffectiveAbvForCalculations, renderAbvValue } from '../runtime/abv.js';
import { renderModeRuntimeCard, getStartAvailabilityState } from '../runtime/bars.js';
import { updateInteractiveScheme } from '../ui/scheme.js';
import { updateLandingUi } from '../ui/landing.js';
import { syncOperatorViewAuto } from '../ui/operator-view.js';
import { updateCloudUiFromStatus } from '../cloud/cloud-config.js';
import { formatProcessPhase, formatUptime } from './utils.js';
import { addLog } from './logs.js';
import { updateProcessNotifications } from '../runtime/process-notifications.js';
import { updateContainerChangeModal } from '../runtime/container-change-modal.js';
import { updateSafetyModal } from '../runtime/safety-modal.js';
import { showNotification } from './notifications.js';
import { syncStirrerUi } from '../settings/equipment.js';
import { syncMonitorGaugeVisibility } from '../ui/monitor-gauges.js';
import { updateMiniChart } from '../ui/mini-chart.js';
import { updateKpiStrip } from '../ui/kpi-strip.js';
import { getStatusPower, getStatusPressure, getStatusPump } from './status-values.js';
import { updateConnectionStatus } from './websocket.js';
import { isStatusStale } from './status-freshness.js';

function normalizeStatusTemps(data = {}) {
    const temps = data.temps && typeof data.temps === 'object' ? data.temps : {};
    const pick = (key, legacyKey) => {
        const value = temps[key] ?? data[legacyKey];
        if (value === undefined || value === null) return undefined;
        const num = Number(value);
        return Number.isFinite(num) ? num : undefined;
    };

    return {
        cube: pick('cube', 't_cube'),
        columnBottom: pick('columnBottom', 't_column_bottom'),
        columnTop: pick('columnTop', 't_column_top'),
        reflux: pick('reflux', 't_reflux'),
        tsa: pick('tsa', 't_tsa'),
        waterIn: pick('waterIn', 't_water_in'),
        waterOut: pick('waterOut', 't_water_out')
    };
}

let statusRequestInFlight = false;
let fractionConfirmationKey = '';
let fractionConfirmationInFlight = false;
let fractionNextInFlight = false;
let freshnessLockTimer = null;

export function handleFractionProgramConfirmation(data = {}) {
    const fractionProgram = data.fractionProgram && typeof data.fractionProgram === 'object'
        ? data.fractionProgram
        : {};
    if (!fractionProgram.waitingForConfirmation) {
        fractionConfirmationKey = '';
        return;
    }

    const prompt = String(fractionProgram.confirmationPrompt || 'Install the collection container and confirm');
    const key = `${Number(fractionProgram.currentStep) || 0}:${prompt}`;
    if (fractionConfirmationInFlight || fractionConfirmationKey === key) return;

    fractionConfirmationKey = key;
    showNotification('Fraction program requires confirmation', {
        body: prompt,
        requireInteraction: true
    });

    if (!window.confirm(`${prompt}\n\nStart routing and collection?`)) {
        fractionConfirmationKey = '';
        return;
    }
    fractionConfirmationInFlight = true;
    fetch('/api/fraction-program/confirm', { method: 'POST' })
        .then(async (response) => {
            if (!response.ok) {
                const payload = await response.json().catch(() => ({}));
                throw new Error(payload.error || `HTTP ${response.status}`);
            }
            addLog('Fraction routing started after operator confirmation', 'success');
        })
        .catch((error) => {
            fractionConfirmationKey = '';
            addLog(`Fraction confirmation failed: ${error.message}`, 'error');
        })
        .finally(() => {
            fractionConfirmationInFlight = false;
        });
}

export async function requestFractionProgramNext() {
    if (fractionNextInFlight) return;

    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 5000);
    try {
        fractionNextInFlight = true;
        const response = await fetch('/api/fraction-program/next', { method: 'POST', signal: controller.signal });
        if (!response.ok) {
            const payload = await response.json().catch(() => ({}));
            throw new Error(payload.error || `HTTP ${response.status}`);
        }

        addLog('Requested transition to the next fraction', 'success');
        showNotification('Fraction program', {
            body: 'Manual transition to the next fraction was requested.'
        });
        setTimeout(() => {
            loadStatus();
        }, 400);
    } catch (error) {
        const message = error instanceof Error ? error.message : String(error);
        addLog(`Failed to request next fraction: ${message}`, 'error');
        alert(`Не удалось перейти к следующей фракции: ${message}`);
    } finally {
        clearTimeout(timeout);
        fractionNextInFlight = false;
    }
}

export async function confirmFractionProgram() {
    try {
        const response = await fetch('/api/fraction-program/confirm', { method: 'POST' });
        const payload = await response.json().catch(() => ({}));
        if (!response.ok) throw new Error(payload.error || `HTTP ${response.status}`);
        addLog('Fraction routing confirmed', 'success');
    } catch (error) {
        addLog(`Fraction confirmation failed: ${error.message}`, 'error');
    }
}

if (typeof window !== 'undefined') {
    window.requestFractionProgramNext = requestFractionProgramNext;
    window.confirmFractionProgram = confirmFractionProgram;
}

// ============================================================================

// Загрузка статуса и обновление кнопок

// ============================================================================



export async function loadStatus() {
    if (statusRequestInFlight) {
        return;
    }

    try {
        statusRequestInFlight = true;

        const response = await fetch('/api/status');

        if (!response.ok) {
            // Если статус недоступен (401/404/5xx) — не оставляем UI в "случайном" состоянии.
            // Делаем безопасный фолбэк: считаем процесс остановленным и отключаем управляющие кнопки по state.
            const msg = `✗ Статус недоступен (/api/status): HTTP ${response.status}`;
            addLog(msg, 'error');

            // Сбросить состояние, чтобы кнопки не выглядели как "процесс запущен"
            setIsConnected(false);
            updateConnectionStatus(false);
            setCurrentMode(MODE_IDLE);
            setCurrentPaused(false);
            updateButtonStates();
            return;
        }



        const data = await response.json();
        setIsConnected(true);
        updateConnectionStatus(true);



        // Обновить состояние процесса

        // Нормализуем mode: ожидаем число (0=IDLE), но на прокси/кастомных сборках
        // может прилететь строка. Для кнопок достаточно корректно определить IDLE.
        setCurrentMode(resolveMode(data.mode, data.modeStr));
        setCurrentPaused(Boolean(data.paused));



        // Сохранить мощность ТЭНа из настроек

        if (data.equipment && data.equipment.heaterPowerW) {

            setMaxHeaterPower(data.equipment.heaterPowerW);

            updateHeaterSlider();

        }



        // Обновить UI с новым форматом данных (не должен ломать обновление кнопок)
        try {
            updateUIFromStatus(data);
            document.dispatchEvent(new CustomEvent('runtime-status-updated'));
        } catch (e) {
            console.error('updateUIFromStatus error:', e);
        }



        // Обновить состояние кнопок
        updateButtonStates();



    } catch (e) {

        console.error('Ошибка загрузки статуса:', e);

        setIsConnected(false);
        updateConnectionStatus(false);
    } finally {
        statusRequestInFlight = false;
    }
}



export function updateUIFromStatus(data) {
    let phaseText = '-';
    updateRuntimeStateFromStatus(data);
    updateContainerChangeModal(data);
    handleFractionProgramConfirmation(data);
    updateSafetyModal(data);
    syncMonitorGaugeVisibility();
    syncOperatorViewAuto();
    updateProcessNotifications();

    // Режим


    if (data.modeStr !== undefined || data.mode !== undefined) {

        const modeEl = document.getElementById('mode');

        if (modeEl) {
            const resolvedMode = resolveMode(data.mode, data.modeStr);

            modeEl.textContent = getModeLabel(resolvedMode).toUpperCase();
            modeEl.className = `value ${getModeCssClass(resolvedMode)}`;

        }

    }



    // Фаза

    if (data.phaseStr !== undefined) {

        const phaseEl = document.getElementById('phase');

        if (phaseEl) {

            phaseText = formatProcessPhase(data.phaseStr, '-');
            phaseEl.textContent = phaseText;

        }

    }

    // Cloud (IoT tunnel)
    updateCloudUiFromStatus(data);



    // Температуры

    const temps = normalizeStatusTemps(data);

    if (temps.cube !== undefined) {

        const el = document.getElementById('temp-cube');

        if (el) el.textContent = temps.cube.toFixed(1) + '°C';

    }

    if (temps.columnBottom !== undefined) {

        const el = document.getElementById('temp-column-bottom');

        if (el) el.textContent = temps.columnBottom.toFixed(1) + '°C';

    }

    if (temps.columnTop !== undefined) {

        const el = document.getElementById('temp-column-top');

        if (el) el.textContent = temps.columnTop.toFixed(1) + '°C';

    }

    if (temps.reflux !== undefined) {

        const el = document.getElementById('temp-reflux');

        if (el) el.textContent = temps.reflux.toFixed(1) + '°C';

    }

    if (temps.tsa !== undefined) {

        const el = document.getElementById('temp-tsa');

        if (el) el.textContent = temps.tsa.toFixed(1) + '°C';

    }



    // Давление

    if (runtimeMonitorState.temperatureChannels?.columnBottom?.valid === false) {
        const el = document.getElementById('temp-column-bottom');
        if (el) el.textContent = '--°C';
    }
    if (runtimeMonitorState.temperatureChannels?.columnTop?.valid === false) {
        const el = document.getElementById('temp-column-top');
        if (el) el.textContent = '--°C';
    }
    if (runtimeMonitorState.temperatureChannels?.reflux?.valid === false) {
        const el = document.getElementById('temp-reflux');
        if (el) el.textContent = '--°C';
    }
    if (runtimeMonitorState.temperatureChannels?.tsa?.valid === false) {
        const el = document.getElementById('temp-tsa');
        if (el) el.textContent = '--°C';
    }
    if (runtimeMonitorState.temperatureChannels?.waterIn?.valid === false) {
        const el = document.getElementById('landing-water-in');
        if (el) el.textContent = '--.-°C';
    }
    if (runtimeMonitorState.temperatureChannels?.waterOut?.valid === false) {
        const el = document.getElementById('landing-water-out');
        if (el) el.textContent = '--.-°C';
    }

    if (data.pressure) {

        if (data.pressure.cube !== undefined) {

            const el = document.getElementById('pressure-cube');

            if (el) el.textContent = data.pressure.cube.toFixed(1) + ' мм рт.ст.';

        }

        if (data.pressure.atm !== undefined) {

            const el = document.getElementById('pressure-atm');

            if (el) el.textContent = data.pressure.atm.toFixed(1) + ' гПа';

        }

    }



    // Мощность

    if (data.power) {

        if (data.power.voltage !== undefined) {

            const el = document.getElementById('power-voltage');

            if (el) el.textContent = data.power.voltage.toFixed(1) + ' V';

        }

        if (data.power.current !== undefined) {

            const el = document.getElementById('power-current');

            if (el) el.textContent = data.power.current.toFixed(2) + ' A';

        }

        if (data.power.power !== undefined) {

            const el = document.getElementById('power-power');

            if (el) el.textContent = data.power.power.toFixed(0) + ' W';

            const distPowerFact = document.getElementById('dist-start-power-fact');
            if (distPowerFact) distPowerFact.value = data.power.power.toFixed(0);

        }

        if (data.power.energy !== undefined) {

            const el = document.getElementById('power-energy');

            if (el) el.textContent = data.power.energy.toFixed(3) + ' кВт·ч';

        }

        if (data.power.frequency !== undefined) {

            const el = document.getElementById('power-frequency');

            if (el) el.textContent = data.power.frequency.toFixed(1) + ' Гц';

        }

        if (data.power.pf !== undefined) {

            const el = document.getElementById('power-pf');

            if (el) el.textContent = data.power.pf.toFixed(2);

        }

    }

    if (data.power?.available === false) {
        const voltageEl = document.getElementById('power-voltage');
        const currentEl = document.getElementById('power-current');
        const energyEl = document.getElementById('power-energy');
        const frequencyEl = document.getElementById('power-frequency');
        const pfEl = document.getElementById('power-pf');
        const liveVoltageEl = document.getElementById('landing-voltage');
        if (voltageEl) voltageEl.textContent = '-- V';
        if (currentEl) currentEl.textContent = '-- A';
        if (energyEl) energyEl.textContent = '-- кВт·ч';
        if (frequencyEl) frequencyEl.textContent = '-- Гц';
        if (pfEl) pfEl.textContent = '--';
        if (liveVoltageEl) liveVoltageEl.textContent = '-- V';
    }

    if (data.distillation && (data.distillation.powerW !== undefined || data.distillation.powerPercent !== undefined)) {
        const distPowerSet = document.getElementById('dist-start-power-percent');
        if (distPowerSet && document.activeElement !== distPowerSet) {
            const heaterMax = Math.max(1, Number(maxHeaterPower) || 3000);
            const distPowerWatts = data.distillation.powerW !== undefined
                ? Math.max(0, Math.min(heaterMax, Number(data.distillation.powerW) || 0))
                : Math.round((Math.max(0, Math.min(100, Number(data.distillation.powerPercent) || 0)) / 100) * heaterMax);
            distPowerSet.value = String(distPowerWatts);
            distPowerSet.max = String(heaterMax);
            distPowerSet.step = '50';
        }
    }



    // Насос

    if (data.pump) {

        if (data.pump.speedMlH !== undefined) {

            const el = document.getElementById('pump-speed');

            if (el) el.textContent = data.pump.speedMlH.toFixed(0) + ' мл/ч';

            const tbSpeed = document.getElementById('toolbar-pump-speed');

            if (tbSpeed) tbSpeed.textContent = data.pump.speedMlH.toFixed(0) + ' мл/ч';

        }

        if (data.pump.totalMl !== undefined) {

            const el = document.getElementById('pump-volume');

            if (el) el.textContent = data.pump.totalMl.toFixed(0) + ' мл';

        }

    }



    // Объёмы фракций

    if (data.volumes) {

        if (data.volumes.heads !== undefined) {

            const el = document.getElementById('volume-heads');

            if (el) el.textContent = data.volumes.heads.toFixed(0) + ' мл';

        }

        if (data.volumes.body !== undefined) {

            const el = document.getElementById('volume-body');

            if (el) el.textContent = data.volumes.body.toFixed(0) + ' мл';

        }

        if (data.volumes.tails !== undefined) {

            const el = document.getElementById('volume-tails');

            if (el) el.textContent = data.volumes.tails.toFixed(0) + ' мл';

        }

    }



    // Ареометр

    renderAbvValue();



    // Uptime

    if (data.uptime !== undefined) {

        const el = document.getElementById('uptime');

        if (el) el.textContent = formatUptime(data.uptime);
        const opUptime = document.getElementById('operator-uptime');
        if (opUptime) opUptime.textContent = formatUptime(data.uptime);

    }

    updateLandingUi({
        mode: data.mode,
        modeStr: data.modeStr,
        phaseText,
        safetyOk: data.safetyOk,
        alarm: data.alarm,
        currentAlarm: data.currentAlarm,
        v2: data.v2,
        tCube: temps.cube,
        power: getStatusPower(data, 'power', 'power'),
        pressureCube: getStatusPressure(data, 'cube', 'p_cube'),
        pumpSpeed: getStatusPump(data, 'speedMlH', 'pump_speed'),
        abv: getEffectiveAbvForCalculations().value,
        waterIn: temps.waterIn,
        waterOut: temps.waterOut,
        voltage: getStatusPower(data, 'voltage', 'voltage')
    });
    updateMiniChart(data);
    updateKpiStrip(data);
    syncStirrerUi({ syncSpeedInput: true });

    // Обновить интерактивную схему (SVG) — также в polling-режиме
    updateInteractiveScheme(data);

    renderModeRuntimeCard();

}



export function updateButtonStates() {
    // Staleness is time-based: no status frame arrives to trigger a render
    // exactly when the freshness limit expires, so refresh gating periodically.
    if (freshnessLockTimer === null) {
        freshnessLockTimer = setInterval(() => updateButtonStates(), 1000);
    }

    const isIdle = currentMode === MODE_IDLE;
    const statusStale = isStatusStale(runtimeMonitorState.lastStatusAtMs);

    const findModeButton = (modeAction, fallbackOnclick) =>
        document.querySelector(`button[data-mode-action="${modeAction}"]`) ||
        document.querySelector(`button[onclick="${fallbackOnclick}"]`);

    const btnRect = findModeButton('rectification', 'startRectification()');
    const btnManual = findModeButton('manual', 'startManual()');
    const btnDist = findModeButton('distillation', 'startDistillation()');
    const btnMashing = findModeButton('mashing', 'startMashing()');
    const btnHold = findModeButton('hold', 'startHold()');
    const btnNbk = findModeButton('nbk', 'startNbk()');
    const btnFermentation = findModeButton('fermentation', 'startFermentation()');

    const modeButtons = [
        { mode: MODE_RECT, button: btnRect },
        { mode: MODE_MANUAL, button: btnManual },
        { mode: MODE_DIST, button: btnDist },
        { mode: MODE_MASH, button: btnMashing },
        { mode: MODE_HOLD, button: btnHold },
        { mode: MODE_NBK, button: btnNbk },
        { mode: MODE_FERMENTATION, button: btnFermentation }
    ];

    modeButtons.forEach(({ mode, button }) => {
        if (!button) return;

        if (!button.dataset.baseText) {
            button.dataset.baseText = button.textContent.trim();
        }

        const isCurrentMode = currentMode === mode;
        const shouldDisable = statusStale || (!isIdle && !isCurrentMode);

        button.disabled = shouldDisable;
        button.classList.toggle('btn-disabled', shouldDisable);
        button.classList.toggle('btn-active-mode', isCurrentMode);
        button.textContent = isCurrentMode
            ? `Running: ${button.dataset.baseText}`
            : button.dataset.baseText;
    });

    const startAvailability = getStartAvailabilityState(runtimeMonitorState);
    const startButton = document.getElementById('mode-start-button');
    if (startButton) {
        startButton.disabled = startAvailability.disabled || statusStale;
        startButton.classList.toggle('btn-disabled', startAvailability.disabled || statusStale);
        startButton.title = statusStale ? 'Данные статуса устарели — управление заблокировано' : (startAvailability.disabled ? startAvailability.detail : '');
    }

    const startStatus = document.getElementById('mode-start-status');
    if (startStatus) {
        startStatus.classList.remove('is-good', 'is-warn', 'is-danger', 'is-muted');
        startStatus.classList.add(`is-${startAvailability.tone}`);
        startStatus.textContent = `${startAvailability.title}. ${startAvailability.detail}`;
    }

    // Runtime controls: toggle button (pause/resume) + stop
    const findRuntimeButtons = (action, fallbackOnclick) => {
        const byAction = Array.from(document.querySelectorAll(`button[data-runtime-action="${action}"]`));
        const byFallback = Array.from(document.querySelectorAll(`button[onclick="${fallbackOnclick}"]`));
        return Array.from(new Set([...byAction, ...byFallback]));
    };

    const btnStopList = findRuntimeButtons('stop', 'stopProcess()');
    btnStopList.forEach((button) => {
        button.disabled = isIdle || statusStale;
        button.classList.toggle('btn-disabled', isIdle || statusStale);
    });

    const pauseResumeBtn = document.getElementById('runtime-pause-resume-btn');
    if (pauseResumeBtn) {
        const iconEl = pauseResumeBtn.querySelector('.operator-scheme-btn-icon');
        const labelEl = pauseResumeBtn.querySelector('.operator-scheme-btn-label');

        pauseResumeBtn.disabled = isIdle || statusStale;
        pauseResumeBtn.classList.toggle('btn-disabled', isIdle || statusStale);

        pauseResumeBtn.classList.remove('operator-scheme-btn-pause', 'operator-scheme-btn-start');
        if (currentPaused && !isIdle) {
            pauseResumeBtn.classList.add('operator-scheme-btn-start');
            pauseResumeBtn.dataset.runtimeAction = 'resume';
            pauseResumeBtn.setAttribute('onclick', 'resumeProcess()');
            if (iconEl) iconEl.textContent = '▶';
            if (labelEl) labelEl.textContent = 'Запустить';
        } else {
            pauseResumeBtn.classList.add('operator-scheme-btn-pause');
            pauseResumeBtn.dataset.runtimeAction = 'pause';
            pauseResumeBtn.setAttribute('onclick', 'pauseProcess()');
            if (iconEl) iconEl.textContent = '⏸';
            if (labelEl) labelEl.textContent = 'Пауза';
        }
    }

    const tbPauseBtn = document.getElementById('toolbar-pause-btn');
    if (tbPauseBtn) {
        tbPauseBtn.disabled = isIdle || statusStale;
        tbPauseBtn.classList.toggle('btn-disabled', isIdle || statusStale);
        if (currentPaused && !isIdle) {
            tbPauseBtn.classList.replace('warning', 'success');
            tbPauseBtn.innerHTML = '▶ Пуск';
        } else {
            tbPauseBtn.classList.replace('success', 'warning');
            tbPauseBtn.innerHTML = '⏸ Пауза';
        }
    }

    const tbStopBtn = document.getElementById('toolbar-stop-btn');
    if (tbStopBtn) {
        tbStopBtn.disabled = isIdle || statusStale;
        tbStopBtn.classList.toggle('btn-disabled', isIdle || statusStale);
    }

    // Main screen: when IDLE, hide scheme and show CTA to mode selection
    const schemeWrap = document.querySelector('#monitor .operator-scheme-wrap');
    const schemeControls = document.querySelector('#monitor .operator-scheme-controls');
    const modeCta = document.getElementById('monitor-idle-mode-cta');
    const modeCtaTitle = document.getElementById('monitor-idle-cta-title');
    const modeCtaText = document.getElementById('monitor-idle-cta-text');
    const modeCtaButton = document.getElementById('monitor-idle-cta-button');

    if (schemeWrap) schemeWrap.style.display = isIdle ? 'none' : '';
    if (schemeControls) schemeControls.style.display = isIdle ? 'none' : '';
    if (modeCta) modeCta.style.display = isIdle ? 'flex' : 'none';
    if (modeCta) {
        modeCta.classList.remove('is-good', 'is-warn', 'is-danger', 'is-muted');
        modeCta.classList.add(`is-${startAvailability.tone}`);
    }
    if (modeCtaTitle) modeCtaTitle.textContent = startAvailability.title;
    if (modeCtaText) modeCtaText.textContent = startAvailability.detail;
    if (modeCtaButton) {
        modeCtaButton.textContent = startAvailability.disabled ? '🛠 Проверить условия старта' : `🧭 ${startAvailability.buttonLabel}`;
        modeCtaButton.classList.remove('btn-primary', 'btn-warning', 'btn-danger', 'btn-success');
        modeCtaButton.classList.add(
            startAvailability.tone === 'danger'
                ? 'btn-danger'
                : (startAvailability.tone === 'good' ? 'btn-success' : (startAvailability.tone === 'warn' ? 'btn-warning' : 'btn-primary'))
        );
    }

    if (typeof window.renderControlStartState === 'function') {
        window.renderControlStartState();
    }

}


export function updateHeaterSlider() {

    const slider = document.getElementById('heater-power');

    const label = document.querySelector('label[for="heater-power"]');



    if (slider) {

        slider.max = maxHeaterPower;

        slider.step = 50;  // Шаг 50 Вт

    }



    if (label) {

        label.innerHTML = `Мощность нагрева: <span id="heater-value">0</span> Вт (макс ${maxHeaterPower})`;

    }

}
