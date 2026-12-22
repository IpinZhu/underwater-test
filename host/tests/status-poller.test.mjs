import assert from 'node:assert/strict';
import test from 'node:test';
import { createStatusPoller } from '../src/status-poller.ts';

function setup(t, overrides = {}) {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const calls = { reads: 0, failures: 0 };
  const poller = createStatusPoller({
    ready: () => true,
    refresh: async () => { calls.reads++; },
    onError: async () => { calls.failures++; },
    ...overrides,
  });
  t.after(() => poller.stop());
  return { poller, calls };
}

test('refreshes every two seconds and stops when disconnected', async t => {
  const { poller, calls } = setup(t);
  poller.start();
  t.mock.timers.tick(1999);
  assert.equal(calls.reads, 0);
  t.mock.timers.tick(1);
  await poller.waitUntilIdle();
  assert.equal(calls.reads, 1);
  t.mock.timers.tick(2000);
  await poller.waitUntilIdle();
  assert.equal(calls.reads, 2);
  poller.stop();
  t.mock.timers.tick(10000);
  assert.equal(calls.reads, 2);
});

test('pauses during user operations and resumes when ready', async t => {
  let ready = false;
  const { poller, calls } = setup(t, { ready: () => ready });
  poller.start();
  t.mock.timers.tick(2000);
  await poller.waitUntilIdle();
  assert.equal(calls.reads, 0);
  ready = true;
  t.mock.timers.tick(2000);
  await poller.waitUntilIdle();
  assert.equal(calls.reads, 1);
});

test('never overlaps reads and lets a user operation await the current read', async t => {
  let release, reads = 0, settled = false;
  const { poller } = setup(t, { refresh: () => { reads++; return new Promise(resolve => { release = resolve; }); } });
  poller.start();
  t.mock.timers.tick(2000);
  await Promise.resolve();
  const idle = poller.waitUntilIdle().then(() => { settled = true; });
  t.mock.timers.tick(20000);
  await Promise.resolve();
  assert.equal(reads, 1);
  assert.equal(settled, false);
  release();
  await idle;
  assert.equal(settled, true);
  t.mock.timers.tick(2000);
  await Promise.resolve();
  assert.equal(reads, 2);
  release();
  await poller.waitUntilIdle();
});

test('stopping an in-flight read prevents it from scheduling another poll', async t => {
  let release, reads = 0;
  const { poller } = setup(t, { refresh: () => { reads++; return new Promise(resolve => { release = resolve; }); } });
  poller.start();
  t.mock.timers.tick(2000);
  await Promise.resolve();
  poller.stop();
  release();
  await poller.waitUntilIdle();
  t.mock.timers.tick(10000);
  assert.equal(reads, 1);
});

test('a communication failure stops automatic retries until explicitly restarted', async t => {
  let reads = 0;
  const { poller, calls } = setup(t, { refresh: async () => { reads++; throw new Error('serial disconnected'); } });
  poller.start();
  t.mock.timers.tick(2000);
  await poller.waitUntilIdle();
  assert.equal(calls.failures, 1);
  t.mock.timers.tick(10000);
  assert.equal(reads, 1);
  poller.start();
  t.mock.timers.tick(2000);
  await poller.waitUntilIdle();
  assert.equal(reads, 2);
  assert.equal(calls.failures, 2);
});

test('trigger runs an immediate poll without waiting for the first interval', async t => {
  const { poller, calls } = setup(t);
  poller.start();
  poller.trigger();
  await poller.waitUntilIdle();
  assert.equal(calls.reads, 1);
  t.mock.timers.tick(2000);
  await poller.waitUntilIdle();
  assert.equal(calls.reads, 2);
});
