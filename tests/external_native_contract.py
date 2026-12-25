"""Shared checks for the simulated host and isolated real REAPER instances."""
from http.client import HTTPConnection, HTTPResponse, RemoteDisconnected
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import time


class Http:
    def __init__(self, host, port, token):
        self.host, self.port, self.token, self.session = host, port, token, None

    def send(self, method, endpoint, body=None, status=200, **headers):
        conn = HTTPConnection(self.host, self.port, timeout=12)
        if self.token:
            headers.setdefault('Authorization', 'Bearer ' + self.token)
        if self.session:
            headers.setdefault('X-ReaWeb-Session', self.session)
        if body is not None:
            headers.setdefault('Content-Type', 'application/json')
        try:
            conn.request(method, '/api/v1/' + endpoint, body, headers)
            response = conn.getresponse()
            data = json.loads(response.read())
            assert response.status == status and response.will_close, (response.status, endpoint, data.get('error'))
            assert response.getheader('Cache-Control') == 'no-store'
            return data
        finally:
            conn.close()

    def open(self):
        data = self.send('POST', 'session')
        assert data['idleSeconds'] == 120 and data['protocolVersion'] == 1
        self.session = data['session']

    def close(self):
        assert self.send('DELETE', 'session') == {'closed': True}
        assert self.send('GET', 'info', status=404)['error']['code'] == 'INVALID_SESSION'
        self.session = None

    def call(self, method, params=None, error=None):
        body = json.dumps(dict(type='request', id=1, method=method, params=params or {}))
        result = self.send('POST', 'rpc', body)
        assert result['type'] == 'response' and result['id'] == 1
        if error:
            assert result.get('error', {}).get('code') == error, result
            return result['error']
        assert 'result' in result and 'error' not in result, result
        return result['result']


def check_registry(client):
    sdk = Path(__file__).resolve().parents[1] / 'src/vendor/reaper-sdk/sdk/reaper_plugin_functions.h'
    expected = re.findall(r'REAPERAPI_FUNCNAME\((\w+)\)\)\(', sdk.read_text(encoding='utf-8'))
    names = client.call('native.list')
    assert names and sorted(names) == sorted(expected), (len(names), len(expected))
    assert client.call('native.has', {'name': 'GetTrack'})
    assert not client.call('native.has', {'name': 'NoSuchSdkName'})
    info = client.call('native.describe', {'name': 'GetTrack'})
    assert info['name'] == 'GetTrack' and info['returnType'] == 'MediaTrack*' and info['available']
    return len(names)


TRACK = dict(name='GetTrack', args=[0, 0])
COUNT = dict(name='CountTracks', args=[0])


def volume(track):
    return dict(name='GetMediaTrackInfo_Value', args=[track, 'D_VOL'])


def check_batch(client, count):
    result = client.call('native.batch', dict(calls=[COUNT, TRACK, volume({'$result': 1})]))
    assert result[0] == count and 'handle' in result[1]
    assert client.call('native.run', dict(source='return GetMediaTrackInfo_Value(input, "D_VOL");', input=result[1])) == result[2]
    return result[1], result[2]


def disabled(http):
    try:
        http.send('GET', 'info')
    except (RemoteDisconnected, ConnectionResetError, ConnectionAbortedError):
        return
    raise AssertionError('HTTP still active')


def check_early_rejection(http, authenticated):
    # A client can still be uploading when an error is sent based on headers alone.
    size = 256 * 1024
    auth = f'Authorization: Bearer {http.token}\r\n' if authenticated else ''
    headers = (f'POST /api/v1/rpc HTTP/1.1\r\nHost: {http.host}:{http.port}\r\n{auth}'
               f'Content-Type: text/plain\r\nContent-Length: {size}\r\n\r\n')
    with socket.create_connection((http.host, http.port), timeout=3) as sock:
        sock.sendall(headers.encode('ascii'))
        with HTTPResponse(sock) as response:
            response.begin()
            # Finish the upload after the server has committed to the error response.
            sock.sendall(b' ' * size)
            assert response.status == (415 if authenticated else 401)
            expected = 'EXPECTED_JSON' if authenticated else 'AUTH_REQUIRED'
            assert json.loads(response.read())['error']['code'] == expected
            assert sock.recv(1) == b''


def check_native(command, a, b, port, token):
    http = Http('127.0.0.1', port, token)
    caps = a.call('system.getCapabilities')
    assert caps['fullApi'] and not caps['http'] and 'native.call' in caps['methods']
    assert a.call('native.call', COUNT) == 1
    original = a.call('native.call', TRACK)
    disabled(http)
    command('http', value=True)
    assert http.send('GET', 'capabilities')['result']['fullApi']
    assert http.call('native.call', COUNT) == 1
    assert a.call('native.call', volume(original)) == 0.5
    for credential, code in [(None, 'AUTH_REQUIRED'), ('0'*64, 'AUTH_FAILED')]:
        request = dict(type='request', id=1, method='native.call', params=COUNT)
        rejected = Http(http.host, port, credential).send('POST', 'rpc', json.dumps(request), status=401)
        assert rejected['error']['code'] == code
    http.call('auth.authenticate', error='INVALID_REQUEST')
    http.call('api.batch', error='UNKNOWN_METHOD')
    assert Http(http.host, port, None).send('GET', 'info', status=401)['error']['code'] == 'AUTH_REQUIRED'
    assert Http(http.host, port, '0'*64).send('GET', 'info', status=401)['error']['code'] == 'AUTH_FAILED'
    http.send('POST', 'rpc', 'bad', status=400)
    http.send('POST', 'rpc', '{}', status=415, **{'Content-Type': 'text/plain'})
    check_early_rejection(http, authenticated=True)
    check_early_rejection(http, authenticated=False)
    http.send('GET', 'events', status=400)
    http.call('events.subscribe', dict(event='projects-state-changed'), 'SESSION_REQUIRED')
    caps = http.call('system.getCapabilities')
    assert caps['fullApi'] and caps['http'] and 'native.batch' in caps['methods']
    assert check_registry(http) == check_registry(a)
    assert http.call('native.call', COUNT) == 1
    temp = http.call('native.call', TRACK)
    http.call('native.call', volume(temp), 'INVALID_HANDLE')
    t, level = check_batch(a, 1)
    assert level == 0.5
    b.call('native.call', volume(t), 'INVALID_HANDLE')
    a.call('native.call', dict(COUNT, projectEpoch=-1), 'PROJECT_CHANGED')
    a.call('native.call', dict(COUNT, extra=True), 'INVALID_ARGUMENT')
    a.call('native.batch', dict(calls=[volume({'$result': 0})]), 'INVALID_ARGUMENT')
    a.call('native.batch', dict(calls=[COUNT]*2049), 'INVALID_ARGUMENT')
    a.call('native.batch', dict(calls=[COUNT, {'name': 'MissingApi'}]), 'UNKNOWN_API')
    failure = a.call('native.batch', dict(calls=[COUNT, {'name': 'GetTrack'}]), 'INVALID_ARGUMENT')
    assert failure['details']['completed'] == failure['details']['index'] == 1
    a.call('native.run', dict(source=' '*32769), 'NATIVE_DATA_LIMIT')
    http.open()
    h, value = check_batch(http, 1)
    assert value == level and h != t
    http.call('native.call', volume(t), 'INVALID_HANDLE')
    assert http.call('native.call', volume(h)) == value
    sub = http.call('events.subscribe', dict(event='projects-state-changed'))['subscriptionId']
    for _ in range(100):
        events = http.send('GET', 'events')['events']
        if any(e['type'] == 'event' and e['subscriptionId'] == sub for e in events):
            break
        time.sleep(0.02)
    else:
        raise AssertionError('HTTP snapshot missing')
    http.call('events.unsubscribe', dict(subscriptionId=sub))
    assert http.call('native.call', volume(h)) == a.call('native.call', volume(t)) == value
    command('generation')
    a.call('native.call', volume(t), 'INVALID_HANDLE')
    http.call('native.call', volume(h), 'INVALID_HANDLE')
    http.close()
    http.open()
    track = a.call('native.call', TRACK)
    command('http', value=False)
    disabled(http)
    assert a.call('native.call', volume(track)) == value
    assert a.call('native.call', COUNT) == 1
    command('http', value=True)
    http.send('GET', 'info', status=404)
    command('http', value=False)
    assert command('stats')['platforms'] == 0
    print('Full SDK inventory, calls, batch references, script execution, HTTP, event polling and revocation passed')


def check_real(client, host, port, token, count, executable):
    http = Http(host, port, token)
    assert check_registry(http) == check_registry(client)
    assert count > 0
    track, before = check_batch(client, count)
    http.open()
    try:
        remote, gain = check_batch(http, count)
        assert gain == before and remote != track
        http.call('native.call', volume(track), 'INVALID_HANDLE')
        epoch = http.send('GET', 'info')['result']['projectEpoch']
        try:
            assert http.call('native.call', dict(name='SetMediaTrackInfo_Value', args=[remote, 'D_VOL', 0.375], projectEpoch=epoch))
            assert client.call('native.call', volume(track)) == 0.375
        finally:
            client.call('native.call', dict(name='SetMediaTrackInfo_Value', args=[track, 'D_VOL', before], projectEpoch=epoch))
        assert http.call('native.call', volume(remote)) == before
        buffer = http.call('native.call', dict(name='realloc_cmd_register_buf', args=[[1, 2, 3], 3]))
        assert http.call('native.read', buffer) == [1, 2, 3]
        assert http.call('native.release', buffer) is None
        http.call('native.read', buffer, 'INVALID_HANDLE')
        if executable:
            output = subprocess.check_output([str(executable.resolve()), host, str(port)], timeout=20,
                                             env=dict(os.environ, REAWEB_TOKEN=token))
            snapshot = json.loads(output)
            assert snapshot['tracks'] == count and snapshot['firstTrackVolume'] == before and snapshot['version']
    finally:
        http.close()
    return track
