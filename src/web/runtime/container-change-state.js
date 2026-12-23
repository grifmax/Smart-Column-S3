/**
 * Чистое сопоставление статуса ручной ректификации с ожиданием смены тары.
 * Используется и REST-снимком, и WebSocket-кадрами.
 */

export const MANUAL_RECT_MODE_ID = 3;

const PENDING_PHASE_LABELS = Object.freeze({
    0: 'Ожидание',
    1: 'Нагрев',
    2: 'Стабилизация',
    3: 'Головы',
    4: 'Стабилизация после голов',
    5: 'Тело',
    6: 'Хвосты',
    7: 'Продувка',
    8: 'Завершение',
    9: 'Завершено'
});

export function isManualRectMode(data) {
    if (!data || typeof data !== 'object') return false;
    if (typeof data.mode === 'number') return data.mode === MANUAL_RECT_MODE_ID;
    if (typeof data.mode === 'string') {
        const normalized = data.mode.trim().toLowerCase();
        if (normalized === 'manual' || normalized === 'manual_rect') return true;
        if (normalized === String(MANUAL_RECT_MODE_ID)) return true;
    }
    const modeStr = typeof data.modeStr === 'string' ? data.modeStr.trim().toLowerCase() : '';
    return modeStr === 'manual' || modeStr === 'manual_rect';
}

export function pendingPhaseLabel(data) {
    if (!data || typeof data !== 'object') return 'Следующая фракция';
    const fromApi = typeof data.manualRectPendingPhaseStr === 'string'
        ? data.manualRectPendingPhaseStr.trim()
        : '';
    if (fromApi) return fromApi;
    const phase = Number(data.manualRectPendingPhase);
    return Number.isInteger(phase) && PENDING_PHASE_LABELS[phase]
        ? PENDING_PHASE_LABELS[phase]
        : 'Следующая фракция';
}

/**
 * Возвращает действие для модалки:
 * - show: ручная ректификация ждёт подтверждения смены тары;
 * - hide: кадр содержит достаточно данных и ожидание снято;
 * - none: частичный кадр без полей ручной ректификации, состояние не меняем.
 */
export function resolveContainerChangeAction(data) {
    if (!data || typeof data !== 'object') return { action: 'none', phaseLabel: '' };
    const manual = isManualRectMode(data);
    const hasPending = Object.prototype.hasOwnProperty.call(data, 'manualRectContainerChangePending');
    if (manual && hasPending) {
        return data.manualRectContainerChangePending === true
            ? { action: 'show', phaseLabel: pendingPhaseLabel(data) }
            : { action: 'hide', phaseLabel: '' };
    }
    if (!manual && (data.mode !== undefined || data.modeStr !== undefined)) {
        return { action: 'hide', phaseLabel: '' };
    }
    return { action: 'none', phaseLabel: '' };
}
