'use strict';
const el = id => document.getElementById(id), canvas = el('view'), ctx = canvas.getContext('2d');
let current = null, watching = null, queued = false, builtinMeter = false;
const frameCanvas = document.createElement('canvas');
const meterPlot = el('meter-plot'), plot = meterPlot.getContext('2d');
const meterHistory = [], historySeconds = 5;
let meterValues = null;
const show = value => JSON.stringify(value, (_, item) => typeof item === 'bigint' ? String(item) : item, 2);
const report = error => { el('status').textContent = `${error.code || 'ERROR'}: ${error.message}`; };
const action = fn => async () => { try { await fn(); } catch (error) { report(error); } };
function recordMeter({ data }, channels) {
  meterValues = reaper.audio.decodeMeter(data, channels);
  const { processedSeconds: time, rmsMomentary, lufsMomentary } = meterValues;
  const last = meterHistory.at(-1);
  if (last && time < last.time) meterHistory.length = 0;
  if (time <= 0 || time === last?.time) return;
  meterHistory.push({ time, rmsMomentary, lufsMomentary });
  while (meterHistory.length > 1 && meterHistory[1].time < time - historySeconds) meterHistory.shift();
}
function drawMeterHistory() {
  const left = 44, right = meterPlot.width - 16, top = 12, bottom = meterPlot.height - 25;
  const latest = meterHistory.at(-1)?.time ?? 0;
  const x = time => right - (latest - time) * (right - left) / historySeconds;
  const y = value => bottom - (value + 60) * (bottom - top) / 66;
  plot.clearRect(0, 0, meterPlot.width, meterPlot.height);
  plot.strokeStyle = '#30394a';
  plot.fillStyle = '#9daabd';
  plot.font = '12px system-ui';
  plot.textAlign = 'right';
  for (const level of [-60, -45, -30, -15, 0]) {
    const row = y(level);
    plot.beginPath(); plot.moveTo(left, row); plot.lineTo(right, row); plot.stroke();
    plot.fillText(level, left - 7, row + 4);
  }
  for (let ago = historySeconds; ago >= 0; --ago) {
    const column = x(latest - ago);
    plot.beginPath(); plot.moveTo(column, top); plot.lineTo(column, bottom); plot.stroke();
    plot.fillText(ago ? `−${ago}s` : 'Now', column, bottom + 17);
  }
  plot.save();
  plot.beginPath(); plot.rect(left, top, right - left, bottom - top); plot.clip();
  for (const [field, color, dash] of [['rmsMomentary', '#ffc38a', []], ['lufsMomentary', '#71d5b0', [5, 4]]]) {
    plot.strokeStyle = color;
    plot.lineWidth = 2;
    plot.setLineDash(dash);
    plot.beginPath();
    let connected = false;
    for (const point of meterHistory) {
      if (!Number.isFinite(point[field])) { connected = false; continue; }
      const column = x(point.time), row = y(point[field]);
      if (connected) plot.lineTo(column, row); else plot.moveTo(column, row);
      connected = true;
    }
    plot.stroke();
  }
  plot.restore();
}
function draw() {
  queued = false;
  const packet = current?.latest(); if (!packet) return;
  const info = current.info, data = packet.data;
  el('status').textContent = `${info.kind} · sequence ${packet.sequence} · producer drops ${packet.producerDropped} · consumer drops ${current.dropped}`;
  ctx.fillStyle = '#10141c'; ctx.fillRect(0, 0, canvas.width, canvas.height);
  if (info.kind === 'frame') {
    const pixels = new Uint8ClampedArray(info.width * info.height * 4);
    for (let y = 0; y < info.height; ++y) pixels.set(packet.bytes.subarray(y * info.stride, y * info.stride + info.width * 4), y * info.width * 4);
    if (info.format === 'bgra8') for (let i = 0; i < pixels.length; i += 4) [pixels[i], pixels[i + 2]] = [pixels[i + 2], pixels[i]];
    const image = frameCanvas; if (image.width !== info.width || image.height !== info.height) { image.width = info.width; image.height = info.height; }
    image.getContext('2d').putImageData(new ImageData(pixels, info.width, info.height), 0, 0);
    ctx.imageSmoothingEnabled = false; ctx.drawImage(image, 0, 0, canvas.width, canvas.height);
  } else if (info.kind === 'midi') {
    const view = new DataView(packet.bytes.buffer, packet.bytes.byteOffset, packet.bytes.byteLength);
    el('info').textContent = `Device ${view.getUint32(0, true) & 65535}: ` + Array.from(packet.bytes.subarray(16), byte => byte.toString(16).padStart(2, '0')).join(' ');
    while (current.read()) {}
  } else if (info.kind === 'meter') {
    if (!builtinMeter) { el('info').textContent = show({ source: info.source, values: Array.from(data) }); return; }
    ctx.fillStyle = '#71d5b0';
    for (let channel = 0; channel < info.channels; ++channel) ctx.fillRect(20, 20 + channel * (280 / info.channels), Math.min(1, data[channel]) * 820, Math.min(32, 240 / info.channels));
    const values = { ...meterValues };
    for (const [key, value] of Object.entries(values)) {
      if (value instanceof Float32Array) values[key] = Array.from(value);
      else if (typeof value === 'number') values[key] = Number.isFinite(value) ? Number(value.toFixed(3)) : '−∞';
    }
    el('info').textContent = show(values);
    drawMeterHistory();
  } else if (data instanceof Float32Array) {
    const stride = info.kind === 'waveform' ? info.channels * 2 : info.channels || 1;
    ctx.strokeStyle = '#71d5b0'; ctx.beginPath();
    for (let i = 0, count = Math.floor(data.length / stride); i < count; ++i) {
      const x = i * canvas.width / Math.max(1, count - 1);
      const value = info.kind === 'spectrum' ? Math.max(-90, 20 * Math.log10(Math.max(1e-8, data[i * stride]))) / 90 + 1 : (data[i * stride] + 1) / 2;
      const y = canvas.height * (1 - value); if (i) ctx.lineTo(x, y); else ctx.moveTo(x, y);
    }
    ctx.stroke(); if (info.kind === 'audio') while (current.read()) {}
  } else el('info').textContent = `${packet.bytes.length} bytes`;
}
async function detach() {
  if (current) await current.close();
  current = null;
  meterValues = null;
  meterHistory.length = 0;
  el('meter-history').hidden = true;
  el('close').disabled = el('reset').disabled = true;
}
el('open').onclick = action(async () => {
  await detach();
  const kind = el('kind').value;
  builtinMeter = kind === 'meter';
  const selection = el('source').value;
  const aggregate = selection === 'aggregate-track';
  const tap = ['post-fx', 'post-fader'].includes(selection) ? selection : undefined;
  current = kind === 'named stream' ? await reaper.stream.open(el('name').value) : kind === 'midi' ? await reaper.system.openMIDIInput(Number(el('midi').value)) : await reaper.audio.openStream(kind, { source: aggregate || tap ? 'selected-track' : selection, ...(tap ? {tap} : {}), aggregate, fftSize: 2048, updateRate: 30, ...(kind === 'meter' ? { forceMono: el('mono').checked, integratedMode: el('integrated').value } : {}) });
  el('info').textContent = show(current.info); el('close').disabled = false;
  el('reset').disabled = kind !== 'meter';
  const stream = current;
  if (builtinMeter) {
    el('meter-history').hidden = false;
    drawMeterHistory();
  }
  const receive = packet => {
    if (stream !== current) return;
    if (builtinMeter) recordMeter(packet, stream.info.channels);
    if (!queued) { queued = true; requestAnimationFrame(draw); }
  };
  stream.on('data', receive);
  const initial = stream.latest();
  if (initial) receive(initial);
  current.on('error', report); current.on('close', error => { el('status').textContent = error.code; el('close').disabled = el('reset').disabled = true; });
});
el('close').onclick = action(detach);
el('reset').onclick = action(async () => {
  if (!current) return;
  const stream = current;
  await reaper.audio.resetMeter(stream.info.name);
  if (stream === current) { meterHistory.length = 0; drawMeterHistory(); }
});
el('devices').onclick = action(async () => { el('events').textContent = show({ devices: await reaper.system.getDevices(), displays: await reaper.system.getDisplays() }); });
el('watch').onclick = action(async () => {
  const path = await reaper.dialog.selectFolder({ title: 'Watch folder' }); if (!path) return;
  if (watching) await watching();
  watching = await reaper.fs.watch(path, event => { el('events').textContent = show(event); });
  el('unwatch').disabled = false; el('events').textContent = `Watching ${path}`;
});
el('unwatch').onclick = action(async () => { if (watching) await watching(); watching = null; el('unwatch').disabled = true; });
(async () => {
  await reaper.lifecycle.ready;
  for (const device of (await reaper.system.getDevices()).midiInputs) { const option = document.createElement('option'); option.value = device.id; option.textContent = `${device.name}${device.present ? '' : ' (offline)'}`; el('midi').append(option); }
  el('open').disabled = false; el('status').textContent = 'Ready';
})().catch(report);
