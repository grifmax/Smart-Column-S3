import { loadStatus } from '../core/status.js';
import { addLog } from '../core/logs.js';
import { runtimeMonitorState } from '../globals.js';

const COMMAND_TIMEOUT_MS = 5000;

async function fetchWithTimeout(url, options = {}, timeoutMs = COMMAND_TIMEOUT_MS) {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), timeoutMs);
    try {
        return await fetch(url, { ...options, signal: controller.signal });
    } catch (error) {
        if (error?.name === 'AbortError') {
            throw new Error('Таймаут команды: контроллер не ответил вовремя', { cause: error });
        }
        throw error;
    } finally {
        clearTimeout(timer);
    }
}

async function submitProcessCommand(action) {
    const response = await fetchWithTimeout(`/api/process/${action}`, { method: 'POST' }, 8000);
    const data = await response.json().catch(() => ({}));
    if (!response.ok || !data.accepted) {
        throw new Error(data.message || `HTTP ${response.status}`);
    }
    if (!data.queued || !data.commandId) return data.status || 'applied';

    const terminal = new Set(['applied', 'rejected', 'cancelled', 'superseded', 'queue_full']);
    const deadline = Date.now() + 2000;
    while (Date.now() < deadline) {
        await new Promise((resolve) => setTimeout(resolve, 100));
        const statusResponse = await fetchWithTimeout(
            `/api/process/command-status?commandId=${encodeURIComponent(data.commandId)}`,
            { cache: 'no-store' },
            2000
        ).catch(() => null);
        if (!statusResponse?.ok) continue;
        const statusData = await statusResponse.json().catch(() => ({}));
        if (!terminal.has(statusData.status)) continue;
        if (statusData.status !== 'applied') {
            throw new Error(`Команда ${action} не применена: ${statusData.status}`);
        }
        return 'applied';
    }
    return 'queued';
}

async function submitOutputResponse(response, actionLabel) {
    const data = await response.json().catch(() => ({}));
    const commands = Array.isArray(data.commands)
        ? data.commands
        : data.commandId ? [data] : [];
    if (!response.ok && commands.length === 0) {
        throw new Error(data.message || `${actionLabel}: HTTP ${response.status}`);
    }
    const failures = [];
    for (const command of commands) {
        if (command.status === 'rejected') {
            failures.push(command.rejectReason || command.status);
            continue;
        }
        if (!command.queued || !command.commandId) continue;
        const deadline = Date.now() + 2000;
        let terminalStatus = 'queued';
        while (Date.now() < deadline) {
            await new Promise((resolve) => setTimeout(resolve, 100));
            const endpoint = command.commandType === 'control'
                ? '/api/process/command-status'
                : '/api/outputs/command';
            const statusResponse = await fetchWithTimeout(
                `${endpoint}?commandId=${encodeURIComponent(command.commandId)}`,
                { cache: 'no-store' },
                1500
            ).catch(() => null);
            if (!statusResponse?.ok) continue;
            const status = await statusResponse.json().catch(() => ({}));
            if (status.status === 'applied') {
                terminalStatus = 'applied';
                break;
            }
            if (['rejected', 'cancelled', 'superseded', 'queue_full'].includes(status.status)) {
                terminalStatus = status.rejectReason || status.status;
                break;
            }
        }
        if (terminalStatus !== 'applied') failures.push(terminalStatus);
    }
    if (data.accepted === false || data.status === 'rejected') {
        failures.push(data.rejectReason || data.status || 'rejected');
    }
    if (!response.ok && failures.length === 0) {
        failures.push(data.message || `HTTP ${response.status}`);
    }
    if (failures.length) throw new Error(`${actionLabel}: ${failures.join(', ')}`);
    return data;
}

export async function stopProcess() {
    if (!confirm('Остановить процесс?')) return;

    try {
        const status = await submitProcessCommand('stop');
        if (status === 'queued') {
            addLog('Команда остановки принята, но ещё не применена контроллером', 'warning');
            setTimeout(loadStatus, 500);
            return;
        }
        if (status === 'applied') {
            addLog('✅ Процесс остановлен', 'warning');
            setTimeout(loadStatus, 500);
        } else {
            addLog('❌ Ошибка остановки', 'error');
        }
    } catch (e) {
        addLog('❌ Ошибка: ' + e.message, 'error');
    }
}

export async function pauseProcess() {
    try {
        const status = await submitProcessCommand('pause');
        if (status === 'queued') {
            addLog('Команда паузы принята, но ещё не применена контроллером', 'info');
            setTimeout(loadStatus, 500);
            return;
        }
        if (status === 'applied') {
            addLog('✅ Процесс приостановлен', 'info');
            setTimeout(loadStatus, 500);
        } else {
            addLog('❌ Ошибка паузы', 'error');
        }
    } catch (e) {
        addLog('❌ Ошибка: ' + e.message, 'error');
    }
}

export async function resumeProcess() {
    try {
        const status = await submitProcessCommand('resume');
        if (status === 'queued') {
            addLog('Команда возобновления принята, но ещё не применена контроллером', 'info');
            setTimeout(loadStatus, 500);
            return;
        }
        if (status === 'applied') {
            addLog('✅ Процесс возобновлён', 'info');
            setTimeout(loadStatus, 500);
        } else {
            addLog('❌ Ошибка возобновления', 'error');
        }
    } catch (e) {
        addLog('❌ Ошибка: ' + e.message, 'error');
    }
}

export async function updateHeater(value) {
    document.getElementById('heater-value').textContent = value;
    try {
        const response = await fetchWithTimeout('/api/manual/heater', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ powerW: parseInt(value, 10) || 0 })
        });
        await submitOutputResponse(response, 'Heater command');
    } catch (e) {
        addLog('❌ Ошибка установки мощности: ' + e.message, 'error');
    }
}

export function updatePump(value) {
    document.getElementById('pump-value').textContent = value;
    fetchWithTimeout('/api/manual/pump', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ speed: parseInt(value, 10) || 0 })
    })
        .then(async (response) => {
            await submitOutputResponse(response, 'Pump command');
            runtimeMonitorState.pump = {
                ...runtimeMonitorState.pump,
                speedMlH: parseInt(value, 10) || 0
            };
            setTimeout(loadStatus, 300);
        })
        .catch((e) => {
            addLog('❌ Ошибка установки насоса: ' + e.message, 'error');
        });
}

export function toggleValve(name) {
    const currentState = Boolean(runtimeMonitorState?.valves?.[name]);
    const nextState = !currentState;
    fetchWithTimeout('/api/manual/valves', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ [name]: nextState })
    })
        .then(async (response) => {
            await submitOutputResponse(response, 'Valve command');
            // The optimistic UI update is allowed only after applied status,
            // never for a still-queued or rejected output command.
            runtimeMonitorState.valves = {
                ...runtimeMonitorState.valves,
                [name]: nextState
            };
            addLog(`🔄 Клапан ${name}: ${nextState ? 'открыт' : 'закрыт'}`);
            setTimeout(loadStatus, 300);
        })
        .catch((e) => {
            addLog('❌ Ошибка управления клапаном: ' + e.message, 'error');
        });
}
