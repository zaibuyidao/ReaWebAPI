"""Test the real WebKit helper for isolation, or the instrumented one for external navigation."""
import argparse
import functools
import http.server
import json
import os
from pathlib import Path
import select
import socket
import sys
import tempfile
import threading
import time


class PageHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        if self.path == '/isolated.html':
            self.send_header('Cross-Origin-Opener-Policy', 'same-origin')
            self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')
            self.send_header('Permissions-Policy', 'cross-origin-isolated=(self)')
        super().end_headers()


def check_isolated_navigation(root, port, send, until, events):
    origin = f'http://127.0.0.1:{port}'
    (root / 'isolated.html').write_text('<!doctype html><title>Isolated</title>')
    bridge = (Path(__file__).resolve().parents[1] / 'runtime/reaper.js').read_text(encoding='utf-8')
    send(id=1, op='open', uri=origin + '/isolated.html', appOrigin=origin, resourceRoot=str(root),
         isolationRequired=True, lifecycleReload=True, authorization='Bearer navigation-test',
         script='const reawebIsolationRequired = true;\n' + bridge)

    def count(op):
        return sum(e.get('id') == 1 and e['op'] == op for e in events)

    def document(number):
        until(lambda: count('loaded') >= number or count('reload-request') >= number)
        assert count('reload-request') == number - 1, events[-5:]
        until(lambda: count('message') >= number)
        hello = [e['message'] for e in events if e['op'] == 'message' and e['id'] == 1]
        assert count('navigating') == count('loaded') == len(hello) == number, events[-6:]
        assert hello[-1]['method'] == '__reawebHello' and hello[-1]['browser']['crossOriginIsolated'], hello
        return hello[-1]['document']

    first = document(1)
    send(id=1, op='eval', script='location.reload()')
    until(lambda: count('reload-request') == 1)
    assert count('navigating') == 1
    send(id=1, op='reload')
    second = document(2)
    assert second != first
    send(id=1, op='close')
    print('WebKitGTK isolated navigation and host-approved reload passed')


def run(helper, isolation_only):
    with tempfile.TemporaryDirectory(prefix='reaweb-navigation-') as directory:
        root = Path(directory)
        entry = root / 'index.html'
        entry.write_text('<!doctype html><title>Navigation test</title><body>Retained page</body>')
        handler = functools.partial(PageHandler, directory=directory)
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        parent, child = socket.socketpair()
        log = root / 'opened.txt'
        log.touch()
        environment = {**os.environ, 'REAWEB_NAVIGATION_LOG': str(log), 'GDK_BACKEND': 'x11'}
        # Match the production helper's inherited channel descriptor.
        process = os.posix_spawn(str(helper), [str(helper), str(root / 'profile')], environment,
                                file_actions=[(os.POSIX_SPAWN_DUP2, child.fileno(), 3),
                                              (os.POSIX_SPAWN_CLOSE, child.fileno())])
        child.close()
        pending = b''
        events = []

        def send(**message):
            parent.sendall((json.dumps(message) + '\n').encode())

        def until(condition):
            nonlocal pending
            deadline = time.monotonic() + 20
            while not condition() and time.monotonic() < deadline:
                if not select.select([parent], [], [], .05)[0]:
                    continue
                chunk = parent.recv(65536)
                assert chunk, 'WebKit helper exited'
                pending += chunk
                while b'\n' in pending:
                    line, pending = pending.split(b'\n', 1)
                    event = json.loads(line)
                    assert event['op'] != 'error', event
                    if event['op'] == 'message':
                        event['message'] = json.loads(event['message'])
                    events.append(event)
            assert condition(), events[-5:]

        try:
            until(lambda: any(e['op'] == 'ready' for e in events))
            if isolation_only:
                check_isolated_navigation(root, server.server_port, send, until, events)
                return
            url = f'http://127.0.0.1:{server.server_port}/index.html'
            app_origin = 'reaweb://navigation-test'
            for window, uri in enumerate((entry.as_uri(), url, url + '?dev=1', app_origin + '/index.html'), 1):
                script = '''window.retained=42;window.warnings=[];
                    console.warn=text=>warnings.push(text);
                    window.report=()=>reawebPostMessage(JSON.stringify({url:location.href,retained,warnings}));
                    addEventListener('DOMContentLoaded',report);'''
                options = dict(appOrigin=app_origin, resourceRoot=str(root)) if uri.startswith(app_origin) else {}
                send(id=window, op='open', uri=uri, script=script, lifecycleReload=True, **options)
                reports = lambda: [e['message'] for e in events if e.get('id') == window and e['op'] == 'message']
                until(lambda: reports())
                navigations = sum(e['op'] == 'navigating' for e in events)

                def check(script, launches=0, warning=False):
                    before = len(log.read_text().splitlines())
                    count = len(reports())
                    report = (';(()=>{const timer=setInterval(()=>{if(warnings.length){clearInterval(timer);report();}},50);})();'
                              if warning else ';setTimeout(report,150);')
                    send(id=window, op='eval', script='warnings=[];' + script + report)
                    until(lambda: len(reports()) > count)
                    result = reports()[-1]
                    assert result['url'].split('#')[0] == uri and result['retained'] == 42, result
                    assert bool(result['warnings']) == warning, result
                    assert len(log.read_text().splitlines()) == before + launches, script
                    assert sum(e['op'] == 'navigating' for e in events) == navigations
                    assert not any(e['op'] == 'reload-request' for e in events)

                check("location.hash='section'")
                check("const a=document.createElement('a');a.href='https://example.com/link';a.click()", 1)
                assert log.read_text().splitlines()[-1] == 'https://example.com/link'
                check("location.href='http://example.com/href'", 1)
                check("location.assign('https://example.com/assign')", 1)
                check("location.assign('mailto:test@example.com?subject=Hi')", 1)
                check("location.assign('other.html')", warning=True)
                assert 'reaper.window.open(path)' in reports()[-1]['warnings'][0]
                check("location.search='?changed=1'", warning=True)
                check("window.open('https://example.com/popup')")
                check("const b=document.createElement('a');b.href='https://example.com/blank';b.target='_blank';b.click()")
                check("location.href='custom:unsupported'", warning=True)
                check("location.href='https://example.com/fail'", 1, warning=True)
                send(id=window, op='close')
            print('WebKitGTK navigation: file/HTTP/dev entries, external handlers, local/query/hash, popup rejection and failure recovery passed')
        finally:
            parent.close()
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                if os.waitpid(process, os.WNOHANG)[0]:
                    break
                time.sleep(.02)
            else:
                os.kill(process, 9)
                os.waitpid(process, 0)
            server.shutdown()
            server.server_close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('helper', type=Path)
    parser.add_argument('--isolation-only', action='store_true')
    args = parser.parse_args()
    if not os.environ.get('DISPLAY'):
        print('WebKitGTK navigation tests need an X11 display or xvfb-run')
        sys.exit(77)
    run(args.helper.resolve(), args.isolation_only)
