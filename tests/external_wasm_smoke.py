"""Exercise both shipped browser examples in a clean headless Chromium profile."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import secrets
import subprocess
import threading

SCRIPT = r"""
<script>
window.addEventListener("load", async () => {
  const field = name => document.getElementById(name);
  const waitFor = async predicate => {
    for (let i = 0; i < 150; ++i) {
      if (await predicate()) return;
      await new Promise(done => setTimeout(done, 25));
    }
    throw Error(field("status").textContent + " / " + field("state")?.textContent);
  };
  let result = "ok";
  try {
    await waitFor(() => !field("connect").disabled);
    const setup = await (await fetch("setup")).json();
    field("port").value = setup.port;
    field("token").value = setup.token;
    field("connect").click();
    await waitFor(() => field("state").textContent === "Stopped" &&
      field("count").textContent === setup.count + " tracks");
    for (const [button, state] of [["play","Playing"], ["pause","Paused"], ["stop","Stopped"]]) {
      field(button).click();
      await waitFor(() => field("state").textContent === state);
    }
    field("disconnect").click();
    await waitFor(() => field("state").textContent === "Offline");
  } catch (error) {
    result = error.message;
  }
  await fetch("result", {method: "POST", body: result});
});
</script>"""


CONTROLS = r"""
    await waitFor(() => field("status").textContent === "Connected");
    const apply = async id => {
      if (field(id).matches(":disabled")) throw Error(id + " is disabled");
      await field(id).onclick();
      const text = field("control-status").textContent;
      if (!["Ready", "Applied"].includes(text)) throw Error(id + " failed: " + text);
    };
    await apply("load-controls");
    if (field("song").length !== 2 || !field("parameter").value.includes("Level"))
      throw Error("Missing regions or FX parameters");
    for (const [id, expected] of [["play",1], ["pause",2], ["pause",2], ["stop",0]]) {
      await apply(id);
      await waitFor(async () => await call("native.call", {name:"GetPlayState"}) === expected);
    }
    field("source").value = "projects";
    await field("source").onchange();
    const initial = field("song").selectedIndex;
    if (initial !== 0) throw Error("Expected the original tab");
    await apply("next");
    if (field("song").selectedIndex !== 1 || !field("mixer").disabled) throw Error("Wrong tab");
    await apply("previous");
    field("source").value = "regions";
    await field("source").onchange();
    await apply("switch");
    await apply("next");
    await apply("previous");
    if (await call("native.call", {name:"GetCursorPosition"}) !== 0) throw Error("Wrong region");
    await apply("next");
    field("volume").value = "0.5";
    await apply("set-volume");
    for (const id of ["mute", "unmute", "mute"]) await apply(id);
    field("value").value = "0.75";
    await apply("set-fx");
    field("disconnect").click();
    await waitFor(() => field("status").textContent === "Disconnected");
"""


def check_browser(executable, root, port, token, count, controls=False):
    demo = 'external-client' if controls else 'browser-rust-wasm'
    folder = Path(__file__).resolve().parents[1] / 'examples/integrations' / demo
    script = SCRIPT
    if controls:
        script = SCRIPT[:SCRIPT.index('    await waitFor(() => field("state")')] + CONTROLS + SCRIPT[SCRIPT.index('  } catch (error)'):]
    prefix = '/' + secrets.token_hex(16) + '/'
    result = []
    ready = threading.Event()
    types = {'': 'text/html', 'app.js': 'application/javascript', 'style.css': 'text/css',
             'reaweb_remote.wasm': 'application/wasm', 'setup': 'application/json'}

    if controls:
        types.pop('reaweb_remote.wasm')
        types['control.js'] = 'application/javascript'

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            name = self.path[len(prefix):]
            if not self.path.startswith(prefix) or name not in types:
                return self.send_error(404)
            if name == 'setup':
                data = json.dumps(dict(port=port, token=token, count=count)).encode()
            elif name:
                data = (folder / name).read_bytes()
            else:
                data = (folder / 'index.html').read_bytes().replace(b'</body>', script.encode() + b'</body>')
            self.send_response(200)
            self.send_header('Content-Type', types[name])
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            self.wfile.write(data)

        def do_POST(self):
            if self.path != prefix + 'result':
                return self.send_error(404)
            result.append(self.rfile.read(min(512, int(self.headers['Content-Length']))).decode())
            self.send_response(204)
            self.end_headers()
            ready.set()

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = 'http://127.0.0.1:' + str(server.server_port) + prefix
        process = subprocess.Popen([str(executable.resolve()), '--headless', '--no-first-run',
                                    '--disable-background-networking', '--disable-sync',
                                    '--user-data-dir=' + str(root / ('test-' + demo)), url],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            assert ready.wait(30), 'Browser did not finish ' + demo
            assert result == ['ok'], result
        finally:
            server.shutdown()
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)
