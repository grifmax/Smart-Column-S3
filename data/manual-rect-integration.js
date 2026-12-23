/**
 * Legacy-интеграция настроек ручной ректификации (нижняя панель mrect-*).
 * Модалка смены тары теперь живёт в собранном app.js (runtime/container-change-modal.js).
 */

document.addEventListener('DOMContentLoaded', function() {
    console.log('[Manual Rect] Initializing settings...');
    if (typeof initManualRectSettings === 'function') {
        initManualRectSettings();
    }
});

/**
 * Инициализация настроек ручной ректификации
 */
async function initManualRectSettings() {
    try {
        await loadManualRectSettings();
        attachManualRectEventListeners();
    } catch (e) {
        console.error('[Manual Rect] Failed to initialize settings:', e);
    }
}

/**
 * Загрузка настроек ручной ректификации
 */
async function loadManualRectSettings() {
    try {
        const response = await fetch('/api/settings/manual-rect');
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }

        const settings = await response.json();
        updateManualRectUI(settings);
    } catch (e) {
        console.error('[Manual Rect] Failed to load settings:', e);
    }
}

/**
 * Обновление UI настроек
 */
function updateManualRectUI(settings) {
    const fields = {
        'mrect-heads-power': settings.headsPowerW || 2500,
        'mrect-body-power': settings.bodyPowerW || 2000,
        'mrect-tails-power': settings.tailsPowerW || 1500,
        'mrect-heads-speed': settings.headsSpeedMlH || 300,
        'mrect-body-speed': settings.bodySpeedMlH || 600,
        'mrect-heads-volume': settings.headsTargetVolumeMl || 0,
        'mrect-body-volume': settings.bodyTargetVolumeMl || 0,
        'mrect-tails-volume': settings.tailsTargetVolumeMl || 0
    };

    for (const [id, value] of Object.entries(fields)) {
        const el = document.getElementById(id);
        if (el) {
            el.value = value;
        }
    }

    const soundCheckbox = document.getElementById('mrect-sound-enabled');
    if (soundCheckbox) {
        soundCheckbox.checked = settings.fractionChangeSoundEnabled !== false;
    }
}

/**
 * Подключение обработчиков событий
 */
function attachManualRectEventListeners() {
    const saveBtn = document.getElementById('mrect-save-btn');
    if (saveBtn) {
        saveBtn.addEventListener('click', saveManualRectSettings);
    }

    const resetBtn = document.getElementById('mrect-reset-btn');
    if (resetBtn) {
        resetBtn.addEventListener('click', () => {
            if (confirm('Сбросить настройки к значениям по умолчанию?')) {
                updateManualRectUI({
                    headsPowerW: 2500,
                    bodyPowerW: 2000,
                    tailsPowerW: 1500,
                    headsSpeedMlH: 300,
                    bodySpeedMlH: 600,
                    headsTargetVolumeMl: 0,
                    bodyTargetVolumeMl: 0,
                    tailsTargetVolumeMl: 0,
                    fractionChangeSoundEnabled: true
                });
            }
        });
    }
}

/**
 * Сохранение настроек ручной ректификации
 */
async function saveManualRectSettings() {
    const settings = {
        headsPowerW: parseFloat(document.getElementById('mrect-heads-power').value),
        bodyPowerW: parseFloat(document.getElementById('mrect-body-power').value),
        tailsPowerW: parseFloat(document.getElementById('mrect-tails-power').value),
        headsSpeedMlH: parseFloat(document.getElementById('mrect-heads-speed').value),
        bodySpeedMlH: parseFloat(document.getElementById('mrect-body-speed').value),
        headsTargetVolumeMl: parseFloat(document.getElementById('mrect-heads-volume').value),
        bodyTargetVolumeMl: parseFloat(document.getElementById('mrect-body-volume').value),
        tailsTargetVolumeMl: parseFloat(document.getElementById('mrect-tails-volume').value),
        fractionChangeSoundEnabled: document.getElementById('mrect-sound-enabled').checked
    };

    if (settings.headsPowerW < 100 || settings.headsPowerW > 10000) {
        alert('❌ Мощность голов должна быть от 100 до 10000 Вт');
        return;
    }
    if (settings.bodyPowerW < 100 || settings.bodyPowerW > 10000) {
        alert('❌ Мощность тела должна быть от 100 до 10000 Вт');
        return;
    }
    if (settings.tailsPowerW < 100 || settings.tailsPowerW > 10000) {
        alert('❌ Мощность хвостов должна быть от 100 до 10000 Вт');
        return;
    }
    if (settings.headsSpeedMlH < 10 || settings.headsSpeedMlH > 5000) {
        alert('❌ Скорость голов должна быть от 10 до 5000 мл/ч');
        return;
    }
    if (settings.bodySpeedMlH < 10 || settings.bodySpeedMlH > 5000) {
        alert('❌ Скорость тела должна быть от 10 до 5000 мл/ч');
        return;
    }

    try {
        const response = await fetch('/api/settings/manual-rect', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(settings)
        });

        const result = await response.json();

        if (response.ok && result.success) {
            alert('✅ Настройки сохранены');
            if (typeof addLog === 'function') {
                addLog('Настройки ручной ректификации сохранены', 'info');
            }
        } else {
            throw new Error(result.error || 'Unknown error');
        }
    } catch (e) {
        console.error('[Manual Rect] Failed to save settings:', e);
        alert('❌ Ошибка сохранения: ' + e.message);
    }
}

window.initManualRectSettings = initManualRectSettings;
console.log('[Manual Rect] Legacy settings integration loaded');
