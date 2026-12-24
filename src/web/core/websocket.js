import { ws, setWs, isConnected, setIsConnected, reconnectInterval, setReconnectInterval, runtimeMonitorState } from '../globals.js';
import { startStatusPolling, stopStatusPolling } from '../ui/landing.js';
import { updateUI } from '../ui/update-ui.js';
import { addLog } from './logs.js';
import { isCloudProxyMode } from './cloud-detect.js';
import { isStatusStale, STATUS_STALE_MS } from './status-freshness.js';

let freshnessWatchdog = null;
let freshnessGraceUntil = 0;

// ============================================================================

// WebSocket

// ============================================================================



export function connectWebSocket() {
    if (isCloudProxyMode) {
        setIsConnected(false);
        updateConnectionStatus(false);
        startStatusPolling(true);
        addLog('Cloud proxy mode: WebSocket отключен, используется HTTP polling.', 'info');
        return;
    }

    if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
        return;
    }

    const protocol = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
    const wsUrl = `${protocol}//${window.location.host}/ws`;



    addLog('Подключение к WebSocket...');



    try {

        const socket = new WebSocket(wsUrl);
        setWs(socket);

        socket.onopen = function () {

            setIsConnected(true);
            stopStatusPolling();

            updateConnectionStatus(true);
            // Allow the first frame to arrive before judging freshness; an
            // old timestamp from the previous connection must not close the
            // freshly opened socket two seconds later.
            freshnessGraceUntil = Date.now() + STATUS_STALE_MS;

            addLog('✓ Подключено к контроллеру', 'info');



            // Остановить попытки переподключения

            if (reconnectInterval) {

                clearInterval(reconnectInterval);

            setReconnectInterval(null);

            if (freshnessWatchdog) clearInterval(freshnessWatchdog);
            freshnessWatchdog = setInterval(() => {
                if (ws !== socket || socket.readyState !== WebSocket.OPEN) return;
                if (Date.now() < freshnessGraceUntil) return;
                if (!isStatusStale(runtimeMonitorState.lastStatusAtMs)) return;
                clearInterval(freshnessWatchdog);
                freshnessWatchdog = null;
                setIsConnected(false);
                updateConnectionStatus(false);
                addLog('⚠️ Данные статуса устарели. Управление заблокировано, переподключаемся...', 'warning');
                socket.close();
            }, 2000);

            }

        };



        socket.onmessage = function (event) {

            try {

                const data = JSON.parse(event.data);

                updateUI(data);

            } catch (e) {

                console.error('Ошибка парсинга JSON:', e);

            }

        };



        socket.onerror = function (error) {

            console.error('WebSocket error:', error);

            addLog('✗ Ошибка подключения', 'error');

        };



        socket.onclose = function () {

            setIsConnected(false);
            if (ws === socket) {
                setWs(null);
            }
            startStatusPolling(true);

            updateConnectionStatus(false);

            addLog('⚠️ Соединение разорвано. Переподключение...', 'warning');



            // Попытка переподключения каждые 5 секунд

            if (!reconnectInterval) {

                setReconnectInterval(setInterval(() => {

                    if (!isConnected) {

                        connectWebSocket();

                    }

                }, 5000));

            }

        };

    } catch (e) {

        console.error('Ошибка создания WebSocket:', e);

        updateConnectionStatus(false);
        startStatusPolling(true);

    }

}



export function sendCommand(action, param = '', value = 0) {

    if (ws && ws.readyState === WebSocket.OPEN) {

        const cmd = { action, param, value };

        ws.send(JSON.stringify(cmd));

        addLog(`📤 Команда: ${action} ${param} ${value}`);

    } else {

        addLog('✗ Нет подключения к контроллеру', 'error');

    }

}



export function updateConnectionStatus(connected) {

    const statusDot = document.getElementById('connection-status');

    const statusText = document.getElementById('connection-text');

    if (!statusDot || !statusText) return;



    if (connected) {

        statusDot.className = 'status-indicator online';

        statusText.textContent = 'Подключено';

    } else {

        statusDot.className = 'status-indicator';

        statusText.textContent = 'Отключено';

    }

}
