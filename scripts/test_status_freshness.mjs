import test from 'node:test';
import assert from 'node:assert/strict';
import { STATUS_STALE_MS, isStatusStale } from '../src/web/core/status-freshness.js';

test('missing or invalid status timestamp is stale', () => {
  assert.equal(isStatusStale(0, 100000), true);
  assert.equal(isStatusStale(undefined, 100000), true);
  assert.equal(isStatusStale(NaN, 100000), true);
});
test('fresh frames keep controls available and old frames go stale', () => {
  assert.equal(isStatusStale(99000, 100000), false);
  assert.equal(isStatusStale(100000 - STATUS_STALE_MS, 100000), false);
  assert.equal(isStatusStale(100000 - STATUS_STALE_MS - 1, 100000), true);
});
