import test from 'node:test';
import assert from 'node:assert/strict';

// Extract the pure function to avoid importing the browser chart at module
// evaluation time; this also catches accidental return to signed subtraction.
import fs from 'node:fs';
const source = fs.readFileSync(new URL('../src/web/ui/mini-chart.js', import.meta.url), 'utf8');
const match = source.match(/export function deviceSampleAgeMs[\s\S]*?\n}/);
assert.ok(match, 'deviceSampleAgeMs export exists');
const moduleUrl = `data:text/javascript;base64,${Buffer.from(match[0]).toString('base64')}`;
const { deviceSampleAgeMs } = await import(moduleUrl);

test('sample from just before 32-bit wrap remains a few seconds old', () => {
  assert.equal(deviceSampleAgeMs(500, 0xFFFFFF00), 756);
});
test('ordinary and zero ages stay unchanged', () => {
  assert.equal(deviceSampleAgeMs(10000, 4000), 6000);
  assert.equal(deviceSampleAgeMs(1234, 1234), 0);
});
