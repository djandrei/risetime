#!/usr/bin/env python3
import base64
import http.client
import json
import os
import secrets
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def port_open(port):
    with socket.socket() as s:
        s.settimeout(0.5)
        return s.connect_ex(('127.0.0.1', port)) == 0


# The token every request sends; set in main().
TOKEN = None


def new_token():
    return 'rt_' + base64.urlsafe_b64encode(secrets.token_bytes(32)).decode().rstrip('=')


def write_token_file(directory, token, mode=0o600):
    path = os.path.join(directory, 'token')
    with open(path, 'w') as handle:
        handle.write(token + '\n')
    os.chmod(path, mode)
    return path


def post(port, path, message, headers=None, token='default'):
    token = TOKEN if token == 'default' else token
    all_headers = {'Content-Type': 'application/json'}
    if token:
        all_headers['Authorization'] = 'Bearer ' + token
    all_headers.update(headers or {})
    request = urllib.request.Request(
        'http://127.0.0.1:%d%s' % (port, path),
        data=json.dumps(message).encode(), headers=all_headers)
    try:
        with urllib.request.urlopen(request, timeout=120) as response:
            body = response.read()
            return response.status, json.loads(body) if body else None
    except urllib.error.HTTPError as error:
        return error.code, error.headers


class RpcClient:
    def __init__(self, port):
        self.port = port
        self.next_id = 1

    def call(self, name, **params):
        status, reply = post(self.port, '/rpc', {
            'jsonrpc': '2.0', 'id': self.next_id, 'method': name, 'params': params})
        self.next_id += 1
        assert status == 200, status
        assert 'error' not in reply, reply
        return reply['result']


class McpClient:
    def __init__(self, port):
        self.port = port
        self.next_id = 1
        status, reply = post(port, '/mcp', {
            'jsonrpc': '2.0', 'id': 0, 'method': 'initialize',
            'params': {'protocolVersion': '2025-06-18', 'capabilities': {},
                       'clientInfo': {'name': 'integration', 'version': '1'}}})
        assert status == 200 and reply['result']['serverInfo']['name'] == 'Risetime', reply
        status, _ = post(port, '/mcp', {
            'jsonrpc': '2.0', 'method': 'notifications/initialized'})
        assert status == 202, status

    def tools(self):
        status, reply = post(self.port, '/mcp', {
            'jsonrpc': '2.0', 'id': self.next_id, 'method': 'tools/list'})
        self.next_id += 1
        return [tool['name'] for tool in reply['result']['tools']]

    def call(self, name, **params):
        status, reply = post(self.port, '/mcp', {
            'jsonrpc': '2.0', 'id': self.next_id, 'method': 'tools/call',
            'params': {'name': name, 'arguments': params}})
        self.next_id += 1
        assert status == 200, status
        result = reply['result']
        assert not result['isError'], result
        return json.loads(result['content'][0]['text'])


class McpStatelessClient:
    VERSION = '2026-07-28'

    def __init__(self, port):
        self.port = port
        self.next_id = 1
        info = self.request('server/discover', {})
        assert self.VERSION in info['supportedVersions'], info
        assert info['resultType'] == 'complete', info

    def request(self, method, params, name=None):
        params = dict(params, _meta={
            'io.modelcontextprotocol/protocolVersion': self.VERSION,
            'io.modelcontextprotocol/clientCapabilities': {}})
        headers = {'MCP-Protocol-Version': self.VERSION, 'Mcp-Method': method,
                   'Accept': 'application/json, text/event-stream'}
        if name:
            headers['Mcp-Name'] = name
        status, reply = post(self.port, '/mcp', {
            'jsonrpc': '2.0', 'id': self.next_id, 'method': method,
            'params': params}, headers)
        self.next_id += 1
        assert status == 200 and 'error' not in reply, (status, reply)
        return reply['result']

    def tools(self):
        return [tool['name'] for tool in self.request('tools/list', {})['tools']]

    def call(self, name, **params):
        result = self.request('tools/call', {'name': name, 'arguments': params}, name)
        assert result['resultType'] == 'complete' and not result['isError'], result
        return result['structuredContent']


class EventStream:
    """A GET /events stream, read event by event."""

    def __init__(self, port, token='default'):
        token = TOKEN if token == 'default' else token
        self.connection = http.client.HTTPConnection('127.0.0.1', port, timeout=30)
        self.connection.request('GET', '/events',
                                headers={'Authorization': 'Bearer ' + token})
        self.response = self.connection.getresponse()
        self.status = self.response.status

    def next(self):
        """The next event as (type, data); comments are skipped."""
        kind, data = None, None
        while True:
            line = self.response.readline()
            assert line, 'the event stream ended'
            line = line.decode().rstrip('\n')
            if line.startswith(':'):
                continue
            if line.startswith('event: '):
                kind = line[7:]
            elif line.startswith('data: '):
                data = json.loads(line[6:])
            elif line == '' and kind:
                return kind, data

    def close(self):
        self.connection.close()


def events(port):
    """/events streams capture events; MCP tools/call streams progress."""
    request = urllib.request.Request('http://127.0.0.1:%d/rpc' % port,
                                     headers={'Authorization': 'Bearer ' + TOKEN})
    try:
        urllib.request.urlopen(request, timeout=10)
        assert False, 'GET /rpc was answered'
    except urllib.error.HTTPError as error:
        assert error.code == 405, error.code
    rpc = RpcClient(port)
    status, _ = post(port, '/events', {})
    if not rpc.call('app_info')['features']['events']:
        # Built with a Qt that cannot stream replies (before 6.8).
        assert status == 404, status
        return
    assert status == 405, status
    assert EventStream(port, token=new_token()).status == 401

    demo = [d for d in rpc.call('list_devices')['devices'] if d['is_demo']][0]

    stream = EventStream(port)
    assert stream.status == 200, stream.status
    assert stream.response.getheader('Content-Type') == 'text/event-stream'
    assert stream.next()[0] == 'ready'

    capture = rpc.call('start_capture', device_id=demo['id'], mode='timed',
                       samplerate=1000000, sample_count=1500000)['capture_id']

    # Progress: the reply is an event stream of notifications, then the result.
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=60)
    connection.request('POST', '/mcp', body=json.dumps({
        'jsonrpc': '2.0', 'id': 77, 'method': 'tools/call',
        'params': {'name': 'wait_capture', 'arguments': {'capture_id': capture},
                   '_meta': {'progressToken': 'integration'}}}), headers={
        'Authorization': 'Bearer ' + TOKEN, 'Content-Type': 'application/json',
        'Accept': 'application/json, text/event-stream',
        'MCP-Protocol-Version': '2025-06-18'})
    response = connection.getresponse()
    assert response.status == 200, response.status
    assert response.getheader('Content-Type') == 'text/event-stream', \
        response.getheader('Content-Type')
    messages = [json.loads(line[6:]) for line in
                response.read().decode().split('\n') if line.startswith('data: ')]
    connection.close()
    progress = [m['params']['progress'] for m in messages[:-1]]
    assert progress and all(m['method'] == 'notifications/progress'
                            for m in messages[:-1]), messages
    assert progress == sorted(set(progress)), progress
    assert messages[-1]['id'] == 77, messages[-1]
    assert messages[-1]['result']['structuredContent']['finished'], messages[-1]

    # decoder_output says how much text there is and, last, that decoding
    # is complete.
    decoder = rpc.call('add_decoder', capture_id=capture, decoder='uart',
                       channels={'rx': 'D0'})['decoder_id']
    seen = []
    while not any(k == 'decoder_output' and d['complete'] for k, d in seen):
        seen.append(stream.next())
    outputs = [d for k, d in seen if k == 'decoder_output']
    assert all(d['decoder_id'] == decoder and isinstance(d['text_bytes'], (int, float))
               for d in outputs), outputs
    rpc.call('close_capture', capture_id=capture)

    while seen[-1][0] != 'capture_closed':
        seen.append(stream.next())
    kinds = [kind for kind, _ in seen]
    assert kinds[0] == 'capture_started', kinds
    assert ('capture_state', 'ended') in [(k, d.get('state')) for k, d in seen], seen
    assert all(d['capture_id'] == capture for _, d in seen), seen

    # At most 8 streams per token; closed ones free their place.
    streams = [stream] + [EventStream(port) for _ in range(7)]
    assert all(s.status == 200 for s in streams), [s.status for s in streams]
    refused = EventStream(port)
    assert refused.status == 429, refused.status
    refused.close()
    for each in streams:
        each.close()
    time.sleep(0.5)
    again = EventStream(port)
    assert again.status == 200, 'closed streams were not noticed: %d' % again.status
    again.close()


def scenario(client, directory, label):
    info = client.call('app_info')
    assert info['interface_version'] == '2.16.0', info

    devices = client.call('list_devices')['devices']
    demo = [device for device in devices if device['is_demo']]
    assert demo, devices

    capture = client.call(
        'start_capture', device_id=demo[0]['id'], mode='timed',
        samplerate=1000000, sample_count=20000,
        channels=['D0', 'D1', 'D2', 'D3', 'D4', 'D5', 'D6', 'D7'])['capture_id']
    waited = client.call('wait_capture', capture_id=capture)
    assert waited['finished'] and waited['samples'] == 20000, waited
    assert waited['end_reason'] == 'completed', waited
    assert waited['requested_samples'] == 20000, waited
    status = client.call('capture_status', capture_id=capture)
    assert status['state'] == 'ended' and status['owner'].startswith('Token file'), status

    activity = client.call('analyze_channels', capture_id=capture)['channels']
    assert [c['channel'] for c in activity] == ['D0', 'D1', 'D2', 'D3', 'D4',
                                                'D5', 'D6', 'D7'], activity
    # The demo's D0 (the sigrok logo pattern) is active but neither a UART
    # nor periodic (its periods are 4, 7, 9 and 12 samples).
    assert activity[0]['active'] and activity[0]['edges'] > 0, activity[0]
    assert activity[0]['uart_guess'] is None, activity[0]
    assert 'frequency' not in activity[0], activity[0]

    decoder = client.call('add_decoder', capture_id=capture, decoder='timing',
                          channels={'data': 'D0'})['decoder_id']
    rows = client.call('get_decoder_rows', capture_id=capture, decoder_id=decoder,
                       limit=5000)
    assert rows['complete'] and rows['total'] > 0, rows
    table = os.path.join(directory, label + '-table.csv')
    exported = client.call('export_decoder_table', capture_id=capture,
                           decoder_id=decoder, path=table,
                           columns=['sample', 'value'])
    assert exported['rows'] > 0, exported
    with open(table) as handle:
        lines = handle.read().splitlines()
    assert lines[0] == '"sample","value"', lines[0]
    assert len(lines) == exported['rows'] + 1
    assert rows['total'] == exported['rows'], (rows['total'], exported['rows'])

    raw = os.path.join(directory, label + '-raw.bin')
    client.call('export_raw_data', capture_id=capture, path=raw, format='binary')
    assert os.path.getsize(raw) == 20000, os.path.getsize(raw)

    saved = os.path.join(directory, label + '-capture.sr')
    client.call('save_capture', capture_id=capture, path=saved, with_setup=True)
    client.call('close_capture', capture_id=capture)
    closed = [c for c in client.call('list_captures')['captures']
              if c['capture_id'] == capture][0]
    assert closed['state'] == 'closed' and closed['closed_by'] == 'client', closed
    assert closed['saved_path'] == saved, closed
    assert closed['decoders'][0]['decoder'] == 'timing', closed

    loaded = client.call('load_capture', path=saved)
    assert loaded['samples'] == 20000 and loaded['samplerate'] == 1000000, loaded
    # list_files shows the saved capture and its setup file.
    listed = client.call('list_files', pattern=label + '-capture.*')['files']
    assert [f['name'] for f in listed if f['name'].endswith('.sr')] == \
        [label + '-capture.sr'], listed
    assert [f for f in listed if f['name'].endswith('.sr')][0]['has_setup'], listed
    # The setup file brought the decoder back, numbered from 1.
    assert [(d['decoder_id'], d['decoder']) for d in loaded['decoders']] == \
        [(1, 'timing')], loaded
    assert loaded['decoders'][0]['stack'][0]['channels'] == {'data': 'D0'}, loaded
    restored = client.call('get_decoder_rows', capture_id=loaded['capture_id'],
                           decoder_id=1, limit=5000)
    assert restored['total'] == rows['total'], (restored['total'], rows['total'])

    # save_path: saved as soon as the capture ends.
    early = os.path.join(directory, label + '-early.sr')
    started = client.call('start_capture', device_id=demo[0]['id'],
                          mode='timed', samplerate=1000000, sample_count=10000,
                          save_path=early)
    assert started['save_path'] == early, started
    waited = client.call('wait_capture', capture_id=started['capture_id'])
    assert waited['saved_path'] == early and 'save_error' not in waited, waited
    assert os.path.getsize(early) > 0
    client.call('close_capture', capture_id=started['capture_id'])
    again = os.path.join(directory, label + '-reloaded.bin')
    client.call('export_raw_data', capture_id=loaded['capture_id'], path=again,
                format='binary')
    client.call('close_capture', capture_id=loaded['capture_id'])

    with open(raw, 'rb') as first, open(again, 'rb') as second:
        assert first.read() == second.read(), 'saved capture differs'

    # CSV with analog channels: named columns, and a second export and a
    # save still work (libsigrok's label=channel freed the analog names,
    # and the second export crashed with a double free).
    mixed = client.call('start_capture', device_id=demo[0]['id'], mode='timed',
                        samplerate=1000000, sample_count=1000,
                        channels=['D0', 'D1', 'A0', 'A1'])['capture_id']
    client.call('wait_capture', capture_id=mixed)
    for n, extra in enumerate(({}, {'start_ms': 0.1, 'end_ms': 0.3})):
        csv_path = os.path.join(directory, '%s-mixed-%d.csv' % (label, n))
        client.call('export_raw_data', capture_id=mixed, path=csv_path,
                    format='csv', **extra)
        with open(csv_path) as handle:
            csv_lines = handle.read().splitlines()
        assert csv_lines[0] == 'D0,D1,A0,A1', csv_lines[:2]
        assert len(csv_lines) == (1001 if n == 0 else 201), len(csv_lines)
    client.call('save_capture', capture_id=mixed,
                path=os.path.join(directory, label + '-mixed.sr'))

    # A decoder added to a capture after a newer capture on the same device
    # keeps the capture's channels (opening the device for the newer one
    # gave its channels new objects, and the older capture got a second
    # set, the analog ones without data).
    newer = client.call('start_capture', device_id=demo[0]['id'],
                        mode='timed', samplerate=1000000,
                        sample_count=1000)['capture_id']
    client.call('wait_capture', capture_id=newer)
    client.call('close_capture', capture_id=newer)
    client.call('add_decoder', capture_id=mixed, decoder='uart',
                channels={'rx': 'D0'})
    names = client.call('capture_status', capture_id=mixed)['channels']
    assert names == ['D0', 'D1', 'A0', 'A1'], names
    client.call('save_capture', capture_id=mixed,
                path=os.path.join(directory, label + '-mixed-2.sr'))
    client.call('close_capture', capture_id=mixed)

    return raw, lines


def start(binary, arguments):
    environment = dict(os.environ, QT_QPA_PLATFORM='offscreen')
    return subprocess.Popen([binary, '-c', '-D', '-d', 'demo'] + arguments,
                            env=environment, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)


def headless(binary, directory, token_file):
    """--headless: no display needed, the server only, and stopping it neither
    asks anything nor replaces the desktop program's saved sessions."""
    port = free_port()
    config = os.path.join(directory, 'headless-config')
    os.makedirs(os.path.join(config, 'Risetime'))
    settings = os.path.join(config, 'Risetime', 'Risetime.conf')
    with open(settings, 'w') as handle:
        handle.write('[Session0]\nmarker=kept\n')
    environment = dict(os.environ, XDG_CONFIG_HOME=config)
    for name in ('DISPLAY', 'WAYLAND_DISPLAY', 'QT_QPA_PLATFORM'):
        environment.pop(name, None)

    def run(arguments, **options):
        return subprocess.Popen([binary, '--headless', '-D', '--automation-port',
                                 str(port)] + arguments, env=environment, **options)

    process = run(['--automation-token-file', token_file,
                   '--automation-folder', directory],
                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(100):
            if port_open(port):
                break
            time.sleep(0.1)
        assert port_open(port), 'the headless server did not start'
        rpc = RpcClient(port)
        assert rpc.call('app_info')['interface_version'], 'no app_info'
        devices = rpc.call('list_devices')['devices']
        assert [d['is_demo'] for d in devices] == [True], devices
        capture = rpc.call('start_capture', device_id=devices[0]['id'],
                           mode='timed', samplerate=1000000,
                           sample_count=1000)['capture_id']
        rpc.call('wait_capture', capture_id=capture)
        kept = rpc.call('start_capture', device_id=devices[0]['id'],
                        mode='timed', samplerate=1000000, sample_count=1000,
                        save_path='headless-kept.sr')['capture_id']
        assert rpc.call('wait_capture', capture_id=kept)['saved_path']

        # A second one on the same port ends with an error.
        second = run([], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert second.wait(timeout=30) == 1, 'a second server did not fail'

        # The capture is open and unsaved; a stop still ends it at once.
        process.terminate()
        assert process.wait(timeout=15) == 0, 'the headless server did not stop'
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()

    with open(settings) as handle:
        saved = handle.read()
    assert 'marker=kept' in saved, saved
    assert '[MainWindow]' not in saved, saved

    # The next run says where the earlier run saved a capture.
    again = run(['--automation-token-file', token_file,
                 '--automation-folder', directory],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(100):
            if port_open(port):
                break
            time.sleep(0.1)
        status, reply = post(port, '/rpc', {
            'jsonrpc': '2.0', 'id': 1, 'method': 'capture_status',
            'params': {'capture_id': kept}})
        message = reply['error']['message']
        assert 'earlier run' in message and 'load_capture' in message, reply
        assert os.path.join(os.path.realpath(directory), 'headless-kept.sr') \
            in message, reply
    finally:
        again.terminate()
        again.wait(timeout=15)

    # Without any token it says that agents cannot connect.
    without_token = run([], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        for _ in range(100):
            if port_open(port):
                break
            time.sleep(0.1)
        time.sleep(0.5)
    finally:
        without_token.terminate()
        output = without_token.communicate(timeout=15)[0].decode(errors='replace')
    assert 'No automation token' in output, output


def wait_for_port(port, process=None):
    for _ in range(100):
        if port_open(port):
            return True
        if process is not None and process.poll() is not None:
            return False
        time.sleep(0.1)
    return port_open(port)


def defaults(binary, directory):
    """The server starts by default, --no-automation and the setting switch
    it off, a busy port does not end the program, and --create-token makes a
    token the server accepts. Uses its own settings, so that neither the
    owner's settings nor their running Risetime are touched."""
    port = free_port()
    config = os.path.join(directory, 'defaults-config')
    os.makedirs(os.path.join(config, 'Risetime'))
    settings = os.path.join(config, 'Risetime', 'Risetime.conf')

    def write_settings(extra=''):
        with open(settings, 'w') as handle:
            handle.write('[Automation]\nport=%d\n%s' % (port, extra))

    environment = dict(os.environ, XDG_CONFIG_HOME=config,
                       QT_QPA_PLATFORM='offscreen')

    def run(arguments, **options):
        options.setdefault('stdout', subprocess.DEVNULL)
        options.setdefault('stderr', subprocess.DEVNULL)
        return subprocess.Popen([binary, '-c', '-D', '-d', 'demo'] + arguments,
                                env=environment, **options)

    def stop(process):
        process.kill()
        return process.communicate()

    # No option: the server starts on the port of the settings.
    write_settings()
    process = run([])
    try:
        assert wait_for_port(port, process), 'no server without --automation'
    finally:
        stop(process)

    # --no-automation, and the setting switched off: no server.
    for arguments, extra in ((['--no-automation'], ''), ([], 'enabled=false\n')):
        write_settings(extra)
        process = run(arguments)
        try:
            time.sleep(3)
            assert process.poll() is None, 'the program ended: %s' % arguments
            assert not port_open(port), 'server despite %s %s' % (arguments, extra)
        finally:
            stop(process)
    write_settings()

    # --no-automation with --automation is refused.
    process = run(['--no-automation', '--automation'])
    assert process.wait(timeout=30) == 2, 'contradicting options accepted'

    # A busy port: the window keeps running and says why there is no server.
    with socket.socket() as holder:
        holder.bind(('127.0.0.1', port))
        holder.listen()
        process = run([], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        time.sleep(3)
        running = process.poll() is None
        # A stop, not a kill, so that the log written so far comes out.
        process.terminate()
        output = process.communicate(timeout=15)[0].decode(errors='replace')
    assert running, 'the program ended on a busy port'
    assert 'could not listen' in output, output

    # --create-token prints a secret alone on standard output.
    folder = os.path.join(directory, 'created')
    created = subprocess.run([binary, '--create-token', 'ci agent',
                              '--token-folder', folder, '--token-scopes', 'read'],
                             env=environment, capture_output=True, timeout=60)
    assert created.returncode == 0, created
    secret = created.stdout.decode().strip()
    assert secret.startswith('rt_') and len(secret) == 46, created.stdout
    assert 'ci agent' in created.stderr.decode(), created.stderr
    assert os.path.isdir(folder), folder

    for arguments in (['--create-token', 'bad', '--token-scopes', 'read,admin'],
                      ['--create-token', 'bad', '--token-folder', 'relative'],
                      ['--create-token', ' ']):
        refused = subprocess.run([binary] + arguments, env=environment,
                                 capture_output=True, timeout=60)
        assert refused.returncode == 2, (arguments, refused)
        assert refused.stdout == b'', refused.stdout

    # The server accepts it, with its scopes.
    process = run([])
    try:
        assert wait_for_port(port, process), 'server did not start'
        status, reply = post(port, '/rpc', {'jsonrpc': '2.0', 'id': 1,
                                            'method': 'app_info'}, token=secret)
        assert status == 200 and reply['result']['interface_version'], reply
        status, reply = post(port, '/rpc', {'jsonrpc': '2.0', 'id': 2,
                                            'method': 'list_files'}, token=secret)
        assert reply['error']['data']['class'] == 'forbidden', reply
    finally:
        stop(process)


def main():
    global TOKEN
    binary = sys.argv[1]
    port = free_port()

    work = tempfile.TemporaryDirectory()
    directory = work.name
    TOKEN = new_token()

    defaults(binary, directory)

    # A token file that others can read is refused.
    loose = write_token_file(directory, TOKEN, 0o644)
    process = start(binary, ['--automation', '--automation-port', str(port),
                             '--automation-token-file', loose])
    assert process.wait(timeout=30) == 1, 'a readable token file was accepted'

    token_file = write_token_file(directory, TOKEN)
    process = start(binary, ['--automation', '--automation-port', str(port),
                             '--automation-token-file', token_file,
                             '--automation-folder', directory])
    try:
        for _ in range(100):
            if port_open(port):
                break
            time.sleep(0.1)
        assert port_open(port), 'server did not start'

        status, _ = post(port, '/rpc', {'jsonrpc': '2.0', 'id': 1,
                                        'method': 'app_info'},
                         {'Origin': 'http://localhost:%d' % port})
        assert status == 403, status
        status, _ = post(port, '/rpc', {'jsonrpc': '2.0', 'id': 1,
                                        'method': 'app_info'},
                         {'Host': 'attacker.example:%d' % port})
        assert status == 403, status

        status, headers = post(port, '/rpc', {'jsonrpc': '2.0', 'id': 1,
                                              'method': 'app_info'}, token=None)
        assert status == 401, status
        assert headers['WWW-Authenticate'].startswith('Bearer'), headers
        status, _ = post(port, '/mcp', {'jsonrpc': '2.0', 'id': 1,
                                        'method': 'tools/list'}, token=new_token())
        assert status == 401, status

        # File paths outside the token's folder are refused.
        rpc = RpcClient(port)
        demo = [d for d in rpc.call('list_devices')['devices'] if d['is_demo']][0]
        capture = rpc.call('start_capture', device_id=demo['id'], mode='timed',
                           samplerate=1000000, sample_count=1000)['capture_id']
        rpc.call('wait_capture', capture_id=capture)
        outside = os.path.join(tempfile.gettempdir(), 'risetime-outside-%d.sr' % port)
        status, reply = post(port, '/rpc', {
            'jsonrpc': '2.0', 'id': 1, 'method': 'save_capture',
            'params': {'capture_id': capture, 'path': outside}})
        assert reply['error']['data']['class'] == 'forbidden', reply
        assert not os.path.exists(outside), outside
        rpc.call('close_capture', capture_id=capture)

        rpc_raw, rpc_table = scenario(RpcClient(port), directory, 'rpc')

        mcp = McpClient(port)
        status, reply = post(port, '/rpc', {'jsonrpc': '2.0', 'id': 1,
                                            'method': 'no_such'})
        methods = reply['error']['message']
        for tool in mcp.tools():
            assert tool in methods, tool
        mcp_raw, mcp_table = scenario(mcp, directory, 'mcp')

        with open(rpc_raw, 'rb') as first, open(mcp_raw, 'rb') as second:
            assert first.read() == second.read(), 'the two forms differ'
        assert rpc_table == mcp_table, 'the two tables differ'

        stateless = McpStatelessClient(port)
        assert stateless.tools() == mcp.tools(), 'tool lists differ'
        new_raw, new_table = scenario(stateless, directory, 'mcp2026')
        with open(rpc_raw, 'rb') as first, open(new_raw, 'rb') as second:
            assert first.read() == second.read(), 'stateless form differs'
        assert rpc_table == new_table, 'stateless table differs'

        # The manual and the prompts are compiled into the program.
        manual = stateless.request('resources/read',
                                   {'uri': 'risetime://manual/automation'},
                                   'risetime://manual/automation')
        assert 'summarize_capture' in manual['contents'][0]['text'], manual
        prompt = stateless.request('prompts/get', {'name': 'identify_bus'},
                                   'identify_bus')
        assert 'detect_protocols' in \
            prompt['messages'][0]['content']['text'], prompt

        events(port)

        assert process.poll() is None, 'the application exited'
    finally:
        process.kill()
        process.wait()

    try:
        headless(binary, directory, token_file)
    finally:
        work.cleanup()

    print('automation integration: OK')


if __name__ == '__main__':
    main()
