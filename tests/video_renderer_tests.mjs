import assert from 'node:assert/strict';
import { videoPreview } from './video_preview_module.mjs';

const { createFrameRenderer } = videoPreview;
let now = 0, next = 1;
const callbacks = new Map();
globalThis.performance = { now: () => now };
globalThis.requestAnimationFrame = callback => { const id = next++; callbacks.set(id, callback); return id; };
globalThis.cancelAnimationFrame = id => callbacks.delete(id);
function wake(at) {
  now = at;
  const pending = [...callbacks.values()];
  callbacks.clear();
  for (const callback of pending) callback(now);
}
const frame = (id, timestamp = id / 60) => ({ timestamp, bytes: new Uint8Array([id]) });

{
  const drawn = [], frames = Array.from({ length: 7 }, (_, i) => frame(i + 1));
  const renderer = createFrameRenderer(value => drawn.push(value));
  for (const value of frames) renderer.push(value);
  assert.equal(callbacks.size, 1);
  wake(8); wake(16); wake(24); wake(32); wake(40); wake(48);
  assert.deepEqual(drawn, frames.slice(1), 'Overload drops only the oldest packet and preserves FIFO order');
  assert.equal(renderer.dropped, 1);
  assert.deepEqual(frames.map(value => [...value.bytes]), [[1], [2], [3], [4], [5], [6], [7]], 'Incoming pixel buffers remain unchanged');
  assert.equal(callbacks.size, 0, 'An empty queue stops scheduling RAF');
  renderer.clear();
  assert.equal(callbacks.size, 0);
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1));
  wake(now + 8); assert.equal(drawn.length, 0);
  wake(now + 8); assert.equal(drawn.length, 1, 'A solitary paused frame renders after the startup wait');
  renderer.clear();
  renderer.push(frame(2)); renderer.push(frame(3));
  wake(now + 1); assert.equal(drawn.length, 2, 'A second packet completes startup without waiting 16 ms');
  renderer.clear();
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1)); renderer.push(frame(2));
  now += 50;
  for (let id = 3; id <= 6; ++id) renderer.push(frame(id));
  for (let i = 0; i < 6; ++i) wake(now + 16);
  assert.deepEqual(drawn.map(value => value.bytes[0]), [1, 2, 3, 4, 5, 6], 'Two queued frames plus four transport arrivals fit without loss');
  assert.equal(renderer.dropped, 0);
  renderer.clear();
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1, 1)); renderer.push(frame(2, 1));
  renderer.push({ ...frame(3, 1), discontinuity: true });
  renderer.push(frame(4, 1));
  wake(now + 16); wake(now + 16);
  assert.deepEqual(drawn.map(value => value.bytes[0]), [3, 4], 'Explicit invalidation clears stale frames even at the same position');
  assert.equal(renderer.dropped, 0);
  renderer.clear();
}
{
  const drawn = [], released = [];
  const renderer = createFrameRenderer(f => drawn.push(f.bytes[0]), f => released.push(f.bytes[0]));
  renderer.push({ ...frame(1, 1), timelineId: 65535 });
  renderer.push({ ...frame(2, 1), timelineId: 65535 });
  renderer.push({ ...frame(3, 1.01), timelineId: 1 });
  wake(now + 1);
  assert.deepEqual(drawn, [3], 'A short seek replaces the old queue at the next refresh');
  assert.deepEqual(released, [1, 2, 3], 'Each shared frame is released exactly once');
  renderer.clear();
}
for (const timestamp of [0, 2]) {
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1, 1)); renderer.push(frame(2, 1.01));
  renderer.push(frame(3, timestamp));
  wake(now + 16);
  assert.deepEqual(drawn.map(value => value.bytes[0]), [3], 'A timestamp discontinuity discards queued pre-seek frames');
  renderer.clear();
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1, 1)); renderer.push(frame(2, 1.01));
  now += 200;
  renderer.push(frame(3, 1.21));
  wake(now + 16); wake(now + 16); wake(now + 16);
  assert.deepEqual(drawn.map(value => value.bytes[0]), [1, 2, 3], 'A playback delay must not discard queued frames as a seek');
  renderer.clear();
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1)); renderer.clear(); renderer.clear();
  wake(now + 20);
  assert.deepEqual(drawn, [], 'Cleanup cancels queued work');
  renderer.push(frame(2)); wake(now + 16);
  assert.equal(drawn.length, 1, 'New data can restart after cleanup');
  renderer.clear();
}
{
  const renderer = createFrameRenderer(() => renderer.clear());
  renderer.push(frame(1)); wake(now + 16);
  assert.equal(callbacks.size, 0, 'Cleanup during drawing cancels the next RAF');
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  for (let i = 1; i <= 4; ++i) renderer.push({ timestamp: i / 60, bytes: { byteLength: 40 * 1024 * 1024 }, id: i });
  wake(now + 16); wake(now + 16); wake(now + 16);
  assert.deepEqual(drawn.map(value => value.id), [2, 3, 4], 'Large frames obey the 128 MiB queue budget');
  assert.equal(renderer.dropped, 1);
  renderer.clear();
}
{
  const drawn = [], renderer = createFrameRenderer(value => drawn.push(value));
  renderer.push(frame(1, 1));
  now += 180; renderer.push(frame(2, 1));
  now += 20; renderer.push(frame(3, 1.2));
  wake(now + 16); wake(now + 16); wake(now + 16);
  assert.deepEqual(drawn.map(value => value.bytes[0]), [1, 2, 3], 'A coarse host position catching up does not discard valid queued frames');
  renderer.clear();
}
{
  const released = [], renderer = createFrameRenderer(() => {}, frame => released.push(frame.bytes[0]));
  for (let n = 1; n <= 7; ++n) renderer.push(frame(n));
  assert.deepEqual(released, [1]);
  wake(now + 17); assert.deepEqual(released, [1, 2]);
  renderer.clear(); renderer.clear(); assert.deepEqual(released, [1, 2, 3, 4, 5, 6, 7]);
  const failed = createFrameRenderer(() => { throw Error('upload failed'); }, frame => released.push(frame.bytes[0]));
  failed.push(frame(8)); assert.throws(() => wake(now + 17), /upload failed/); failed.clear();
  assert.equal(released.filter(n => n === 8).length, 1);
}
{
  const drawn = [], released = [];
  const renderer = createFrameRenderer(f => drawn.push(f.bytes[0]), f => released.push(f.bytes[0]), 'auto');
  renderer.push(frame(1)); wake(now + 2);
  assert.deepEqual(drawn, [1], 'Auto presents a single packet on the next refresh');
  renderer.push(frame(2)); renderer.push(frame(3)); wake(now + 16);
  assert.deepEqual(drawn, [1, 2], 'Short bursts keep FIFO order');
  now += 90; renderer.push(frame(4)); renderer.push(frame(5)); wake(now + 2);
  assert.deepEqual(drawn, [1, 2, 4], 'A stalled auto queue drops stale work');
  renderer.setPresentation('low-latency'); renderer.push(frame(6)); renderer.push(frame(7)); wake(now + 1);
  assert.deepEqual(drawn, [1, 2, 4, 7]);
  assert.equal(renderer.dropped, 3);
  assert.deepEqual(released, [1, 2, 3, 4, 5, 6, 7]);
  assert.equal(callbacks.size, 0);
  assert.throws(() => renderer.setPresentation('unbounded'), RangeError);
  renderer.clear();
}
{
  const completed = [], closed = [], pending = [];
  const canvas = { width: 1, height: 1, getContext: () => ({ transferFromImageBitmap() {} }) };
  globalThis.ImageData = class {};
  globalThis.createImageBitmap = () => new Promise(resolve => pending.push(resolve));
  const renderer = await videoPreview.createVideoRenderer(canvas, { platform: 'macos', presentation: 'auto', onDraw: n => completed.push(n) });
  for (let i = 1; i <= 3; ++i) {
    renderer.push({ ...frame(i), sequence: i, timelineId: i === 3 ? 2 : 1 });
    wake(now + 16);
  }
  assert.equal(pending.length, 3, 'A seek gets a new bitmap budget');
  for (const n of [2, 3, 1]) {
    pending[n - 1]({ close: () => closed.push(n) });
    await Promise.resolve();
  }
  assert.deepEqual(completed, [3]); assert.deepEqual(closed, [2, 1]);
  renderer.dispose(); delete globalThis.createImageBitmap; delete globalThis.ImageData;
}
console.log('Video renderer queue, startup, discontinuity, ownership and cleanup tests passed');

{
  const drawn = [], released = [];
  const big = id => ({ ...frame(id), id, bytes: { byteLength: 3840 * 2160 * 4 } });
  const renderer = createFrameRenderer((f, flush) => drawn.push([f.id, flush]),
    f => released.push(f.id), 'auto', undefined, true);
  renderer.push(big(1));
  assert.equal(drawn.length, 0, 'Auto retains refresh pacing on large frames');
  renderer.setPresentation('low-latency');
  renderer.push(big(2));
  assert.deepEqual(drawn, [[2, true]]);
  assert.equal(callbacks.size, 0, 'Switching modes cancels a pending refresh');
  renderer.push({ ...frame(3), id: 3 });
  assert.equal(callbacks.size, 1, 'Small frames keep refresh pacing');
  renderer.push({ ...big(4), discontinuity: true });
  wake(now + 17);
  assert.deepEqual(drawn, [[2, true], [4, true]], 'No obsolete draw after seek');
  renderer.setPresentation('smooth');
  renderer.push(big(5)); wake(now + 18);
  assert.deepEqual(drawn.at(-1), [5, false]);
  renderer.clear();
  assert.deepEqual(released, [1, 2, 3, 4, 5]);
}
