import test from 'node:test';
import assert from 'node:assert/strict';

import {
    isManualRectMode,
    pendingPhaseLabel,
    resolveContainerChangeAction
} from '../src/web/runtime/container-change-state.js';

test('canonical manual rect status from REST shows container-change prompt', () => {
    const status = {
        mode: 3,
        modeStr: 'manual',
        manualRectContainerChangePending: true,
        manualRectPendingPhase: 5,
        manualRectPendingPhaseStr: 'body'
    };
    assert.equal(isManualRectMode(status), true);
    assert.equal(pendingPhaseLabel(status), 'body');
    assert.deepEqual(resolveContainerChangeAction(status), {
        action: 'show',
        phaseLabel: 'body'
    });
});

test('numeric mode 3 is enough even without modeStr', () => {
    assert.deepEqual(resolveContainerChangeAction({
        mode: 3,
        manualRectContainerChangePending: true,
        manualRectPendingPhase: 5
    }), { action: 'show', phaseLabel: 'Тело' });
});

test('pending false hides prompt, non-manual mode also hides it', () => {
    assert.equal(resolveContainerChangeAction({
        mode: 3,
        modeStr: 'manual',
        manualRectContainerChangePending: false
    }).action, 'hide');
    assert.equal(resolveContainerChangeAction({
        mode: 0,
        modeStr: 'idle',
        manualRectContainerChangePending: true
    }).action, 'hide');
});

test('partial WebSocket frame without pending field keeps current modal state', () => {
    assert.equal(resolveContainerChangeAction({
        mode: 3,
        modeStr: 'manual',
        t_cube: 78
    }).action, 'none');
    assert.equal(resolveContainerChangeAction({ t_cube: 78 }).action, 'none');
});

test('API phase label is preferred over numeric fallback and never empty', () => {
    assert.equal(pendingPhaseLabel({
        manualRectPendingPhaseStr: 'post_heads',
        manualRectPendingPhase: 4
    }), 'post_heads');
    assert.equal(pendingPhaseLabel({ manualRectPendingPhase: 99 }), 'Следующая фракция');
    assert.equal(pendingPhaseLabel(null), 'Следующая фракция');
});
