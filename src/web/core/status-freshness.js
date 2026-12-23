export const STATUS_STALE_MS = 15000;

export function isStatusStale(lastStatusAtMs, nowMs = Date.now(), maxAgeMs = STATUS_STALE_MS) {
    const last = Number(lastStatusAtMs);
    if (!Number.isFinite(last) || last <= 0) return true;
    return (Number(nowMs) - last) > maxAgeMs;
}
