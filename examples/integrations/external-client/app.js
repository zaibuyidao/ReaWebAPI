'use strict';
const $ = id => document.getElementById(id);
const pending = new Map(), subscriptions = new Set(), streams = new Map();
let socket = null, sequence = 0;
function log(label, value) {
  const line = `${label}${value === undefined ? '' : '\n' + JSON.stringify(value, null, 2)}\n\n`;
  $('log').textContent = ($('log').textContent + line).slice(-64000);
  $('log').scrollTop = $('log').scrollHeight;
}
function call(method, params = {}) {
  if (!socket || socket.readyState !== WebSocket.OPEN) return Promise.reject(new Error('Connect first.'));
  const id = ++sequence;
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => { pending.delete(id); reject(new Error(`${method}: response timeout`)); }, 35000);
    pending.set(id, {resolve, reject, timer});
    socket.send(JSON.stringify({type: 'request', id, method, params}));
  });
}
function disconnected() {
  $('remote').disabled = $('transport').disabled = $('mixer').disabled = true;
  $('control-status').textContent = '';
  $('commands').disabled = true;
  $('connect').disabled = false;
  $('disconnect').disabled = true;
  $('status').textContent = 'Disconnected';
  for (const entry of pending.values()) { clearTimeout(entry.timer); entry.reject(new Error('Connection closed.')); }
  pending.clear(); subscriptions.clear();
  for (const entry of streams.values()) entry.socket.close();
  streams.clear();
}
async function connect() {
  const host = $('host').value.trim();
  const octets = host.split('.');
  const [a, b] = octets.map(Number);
  if (octets.length !== 4 || !octets.every(part => /^(0|[1-9]\d{0,2})$/.test(part) && Number(part) <= 255) ||
      !(host === '127.0.0.1' || a === 10 || (a === 172 && b >= 16 && b <= 31) ||
        (a === 192 && b === 168) || (a === 169 && b === 254)))
    throw new Error('Enter 127.0.0.1 or the private IPv4 address of the REAPER computer.');
  const port = Number($('port').value), token = $('token').value.trim();
  if (!Number.isInteger(port) || port < 1 || port > 65535 || !token) throw new Error('Enter a valid port and access token.');
  const connection = socket = new WebSocket(`ws://${host}:${port}`);
  $('connect').disabled = true;
  $('status').textContent = 'Connecting';
  connection.onmessage = event => {
    const message = JSON.parse(event.data);
    if (message.type === 'event') { log(message.service ? `${message.service}.${message.event}` : message.event, message); return; }
    const entry = pending.get(message.id);
    if (!entry) return;
    pending.delete(message.id); clearTimeout(entry.timer);
    if (message.error) entry.reject(new Error(`${message.error.code}: ${message.error.message}`));
    else entry.resolve(message.result);
  };
  connection.onclose = () => { if (socket === connection) { socket = null; disconnected(); log('Disconnected. Session resources released by the server.'); } };
  await new Promise((resolve, reject) => { connection.onopen = resolve; connection.onerror = () => reject(new Error('Connection failed. Check REAPER Preferences, the host address, port and firewall.')); });
  log('Authenticated', await call('auth.authenticate', {token, protocolVersion: 1}));
  $('remote').disabled = false;
  $('commands').disabled = false; $('disconnect').disabled = false; $('status').textContent = 'Connected';
  log('system.getInfo', await call('system.getInfo'));
}
function action(id, handler) { $(id).onclick = () => Promise.resolve().then(handler).catch(error => log('Error', error.message)); }
action('connect', connect);
action('disconnect', () => socket?.close());
action('info', async () => log('system.getInfo', await call('system.getInfo')));
action('capabilities', async () => log('system.getCapabilities', await call('system.getCapabilities')));
const projectSummary = () => call('service.invoke', {service: 'runtime', method: 'getProjectSummary'});
action('count', async () => log('Track count', (await projectSummary()).trackCount));
action('project', async () => log('Project and transport', await projectSummary()));
action('service', async () => log('runtime.getInfo', await call('service.invoke', {service: 'runtime', method: 'getInfo'})));
action('subscribe', async () => {
  const result = await call('events.subscribe', {event: 'transport-state-changed'});
  subscriptions.add(result.subscriptionId); log('Subscribed', result);
});
action('unsubscribe', async () => {
  for (const subscriptionId of subscriptions) { await call('events.unsubscribe', {subscriptionId}); subscriptions.delete(subscriptionId); }
  log('Unsubscribed');
});
action('open-stream', async () => {
  const descriptor = await call('stream.open', {name: $('stream-name').value.trim()});
  const binary = new WebSocket(descriptor.endpoint); binary.binaryType = 'arraybuffer';
  const entry = {socket: binary, frames: 0, reported: 0}; streams.set(descriptor.consumerId, entry);
  binary.onmessage = event => {
    const view = new DataView(event.data);
    if (view.byteLength < 40 || view.getUint32(0, false) !== 0x52575301) { binary.close(); log('Invalid stream packet'); return; }
    ++entry.frames;
    if (performance.now() - entry.reported > 1000 || entry.frames === 1) {
      entry.reported = performance.now();
      log('Stream', {name: descriptor.info.name, frames: entry.frames, sequence: view.getBigUint64(8, true).toString(), bytes: view.byteLength - 40});
    }
    binary.send(new Uint8Array([1]));
  };
  binary.onerror = () => log('Stream connection failed');
  binary.onclose = () => log('Stream connection closed', descriptor.info.name);
  log('Stream opened', {consumerId: descriptor.consumerId, info: descriptor.info});
});
action('close-stream', async () => {
  for (const [consumerId, entry] of streams) {
    await call('stream.close', {consumerId}); entry.socket.close(); streams.delete(consumerId);
  }
  log('Streams closed');
});
$('clear').onclick = () => { $('log').textContent = ''; };
