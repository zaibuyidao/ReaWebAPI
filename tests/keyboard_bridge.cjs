const assert = require('node:assert/strict');
const vm = require('node:vm');

module.exports = function runKeyboard(script, context, platform, receive) {
  const {window} = context;
  window.top = window;
  if (platform === 'windows') {
    window.chrome = {webview: {postMessage: receive}};
  } else {
    window.webkit = {messageHandlers: {reaweb: {postMessage: receive}}};
  }
  if (platform === 'linux') {
    // WebKitGTK only accepts messages carrying the prefix added by the injected sender.
    const port = window.webkit.messageHandlers.reaweb;
    const prefix = 'test-page-token/';
    port.postMessage = message => {
      assert.ok(message.startsWith(prefix), 'Keyboard message bypassed the Linux bridge');
      receive(message.slice(prefix.length));
    };
    const send = port.postMessage.bind(port);
    const inject = vm.runInNewContext(`((reawebPostMessage) => { ${script} })`, context);
    inject(message => send(prefix + message));
  } else {
    vm.runInNewContext(script, context);
  }
};
