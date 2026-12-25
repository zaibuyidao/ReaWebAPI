'use strict';
const el = id => document.getElementById(id);
const statusText = text => { el('status').textContent = text; };
let wasm, socket, timer, pending, nextId = 2;
const decoder = new TextDecoder();
function send(ptr, length) {
  socket.send(decoder.decode(new Uint8Array(wasm.memory.buffer, ptr, length)));
}
function close(message) {
  clearInterval(timer);
  if (socket) socket.close();
  socket = null;
  pending = null;
  el('connect').disabled = !wasm;
  el('disconnect').disabled = el('actions').disabled = true;
  el('state').textContent = 'Offline';
  statusText(message);
}
function request(action) {
  if (pending || !socket || socket.readyState !== WebSocket.OPEN) return;
  const id = ++nextId;
  pending = {id, action, time: performance.now()};
  if (!wasm.request(id, action)) close('WebAssembly rejected the request.');
}
function render([count, state, play, cursor]) {
  el('count').textContent = count + ' tracks';
  el('state').textContent = state & 4 ? 'Recording' : state & 2 ? 'Paused' : state & 1 ? 'Playing' : 'Stopped';
  const ms = Math.round(1000 * (state & 3 ? play : cursor));
  const abs = Math.abs(ms);
  el('position').textContent = (ms < 0 ? '−' : '') + String(Math.floor(abs / 60000)).padStart(2, '0') +
    ':' + String(Math.floor(abs / 1000) % 60).padStart(2, '0') + '.' + String(abs % 1000).padStart(3, '0');
}
function receive(event) {
  if (event.target !== socket) return;
  const {id, result, error} = JSON.parse(event.data);
  if (error) return close(error.code + ' · ' + error.message);
  if (id === 1 && result.authenticated) {
    socket.send(JSON.stringify({type: 'request', id: 2, method: 'system.getCapabilities', params: {}}));
  } else if (id === 2) {
    if (!['native.call', 'native.batch'].every(name => result.methods.includes(name)))
      return close('This server does not support the required SDK methods.');
    statusText('Connected · reading the current project');
    el('actions').disabled = false;
    request(0);
    timer = setInterval(() => {
      if (pending && performance.now() - pending.time > 10000) return close('Timed out. Check the project before retrying.');
      request(0);
    }, 500);
  } else if (pending && id === pending.id) {
    const action = pending.action;
    pending = null;
    if (action === 0) render(result);
    else request(0);
  }
}
el('connection').onsubmit = event => {
  event.preventDefault();
  const host = el('host').value.trim(), token = el('token').value.trim();
  const parts = host.split('.'), [a, b] = parts.map(Number);
  if (parts.length !== 4 || !parts.every(s => /^(0|[1-9]\d{0,2})$/.test(s) && +s < 256) ||
      !(host === '127.0.0.1' || a === 10 || a === 172 && b >= 16 && b <= 31 ||
        a === 192 && b === 168 || a === 169 && b === 254)) return statusText('Use a loopback or private IPv4 address.');
  if (!/^[a-f0-9]{64}$/.test(token)) return statusText('Check the access token.');
  const connection = socket = new WebSocket('ws://' + host + ':' + el('port').value);
  el('connect').disabled = true;
  el('disconnect').disabled = false;
  statusText('Connecting…');
  connection.onopen = () => {
    if (socket !== connection) return;
    el('token').value = '';
    connection.send(JSON.stringify({type: 'request', id: 1, method: 'auth.authenticate', params: {token, protocolVersion: 1}}));
  };
  connection.onmessage = receive;
  connection.onclose = () => { if (socket === connection) close('Disconnected. Check the server settings and network.'); };
};
el('disconnect').onclick = () => close('Disconnected.');
['read','play','pause','stop'].forEach((id, action) => {
  el(id).onclick = () => {
    if (pending?.action === 0) pending = null; // A manual command supersedes a pending display refresh.
    request(action);
  };
});
fetch('reaweb_remote.wasm').then(async response => {
  if (!response.ok) throw Error('Build the Rust example first.');
  const {instance} = await WebAssembly.instantiate(await response.arrayBuffer(), {browser: {send}});
  wasm = instance.exports;
  close('WebAssembly ready.');
}).catch(error => statusText('Serve this folder over local HTTP. ' + error.message));
