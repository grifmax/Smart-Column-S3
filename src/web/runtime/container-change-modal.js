/**
 * Модальное окно смены тары для ручной ректификации.
 * Управляется общим состоянием статуса (REST polling и WebSocket).
 */

import { resolveContainerChangeAction } from './container-change-state.js';

let containerChangeModal = null;
let soundPlayed = false;

export function showContainerChangeModal(pendingPhaseStr) {
    if (containerChangeModal) {
        const label = containerChangeModal.querySelector('#container-change-phase');
        if (label) label.textContent = String(pendingPhaseStr || 'Следующая фракция');
        return;
    }

    const modal = document.createElement('div');
    modal.className = 'modal-overlay container-change-modal';
    modal.setAttribute('role', 'alertdialog');
    modal.setAttribute('aria-modal', 'true');
    modal.innerHTML = `
        <div class="modal-dialog">
            <div class="modal-header">
                <h3>🚨 Смена тары</h3>
            </div>
            <div class="modal-body">
                <p class="modal-alert"><strong>⚠️ Отбор остановлен!</strong></p>
                <p class="modal-text">
                    Целевой объем фракции достигнут.<br>
                    Смените тару для следующей фракции: <strong id="container-change-phase"></strong>
                </p>
                <p class="modal-instruction">
                    После смены тары нажмите кнопку "Подтвердить" для продолжения отбора.
                </p>
            </div>
            <div class="modal-footer">
                <button class="btn btn-primary" id="confirm-container-btn">
                    ✅ Подтвердить смену тары
                </button>
            </div>
        </div>
    `;
    const phaseLabel = modal.querySelector('#container-change-phase');
    phaseLabel.textContent = String(pendingPhaseStr || 'Следующая фракция');
    document.body.appendChild(modal);
    containerChangeModal = modal;

    const confirmBtn = modal.querySelector('#confirm-container-btn');
    confirmBtn.addEventListener('click', confirmContainerChange);

    if (!soundPlayed) {
        playContainerChangeSound();
        soundPlayed = true;
    }
}

export function hideContainerChangeModal() {
    if (containerChangeModal) {
        containerChangeModal.remove();
        containerChangeModal = null;
    }
    soundPlayed = false;
}

/** Применить действие, вычисленное из полного статуса или WS-кадра. */
export function updateContainerChangeModal(data) {
    const resolved = resolveContainerChangeAction(data);
    if (resolved.action === 'show') {
        showContainerChangeModal(resolved.phaseLabel);
    } else if (resolved.action === 'hide') {
        hideContainerChangeModal();
    }
}

async function confirmContainerChange() {
    const confirmBtn = document.querySelector('#confirm-container-btn');
    if (confirmBtn) {
        confirmBtn.disabled = true;
        confirmBtn.textContent = '⏳ Подтверждение...';
    }

    try {
        const response = await fetch('/api/process/manual-rect/confirm-container', {
            method: 'POST'
        });
        const result = await response.json().catch(() => ({}));
        if (response.ok && result.success) {
            hideContainerChangeModal();
            if (typeof window.addLog === 'function') {
                window.addLog('✅ Смена тары подтверждена. Отбор возобновлён.', 'info');
            }
            if (typeof window.loadStatus === 'function') {
                window.loadStatus();
            }
        } else {
            throw new Error(result.error || result.message || `HTTP ${response.status}`);
        }
    } catch (e) {
        console.error('Failed to confirm container change:', e);
        if (typeof window.addLog === 'function') {
            window.addLog(`❌ Ошибка подтверждения смены тары: ${e.message}`, 'error');
        }
        if (confirmBtn && confirmBtn.isConnected) {
            confirmBtn.disabled = false;
            confirmBtn.textContent = '✅ Подтвердить смену тары';
        }
    }
}

function playContainerChangeSound() {
    try {
        const AudioCtor = window.AudioContext || window.webkitAudioContext;
        if (!AudioCtor) return;
        const audioContext = new AudioCtor();
        const pulse = (frequency, delayMs) => {
            const oscillator = audioContext.createOscillator();
            const gainNode = audioContext.createGain();
            oscillator.connect(gainNode);
            gainNode.connect(audioContext.destination);
            oscillator.frequency.value = frequency;
            oscillator.type = 'sine';
            const start = audioContext.currentTime + delayMs / 1000;
            gainNode.gain.setValueAtTime(0.3, start);
            gainNode.gain.exponentialRampToValueAtTime(0.01, start + 0.5);
            oscillator.start(start);
            oscillator.stop(start + 0.5);
        };
        pulse(800, 0);
        pulse(1000, 600);
    } catch (e) {
        console.warn('Failed to play container change sound:', e);
    }
}
