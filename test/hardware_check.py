import base64, json, os, secrets, subprocess, sys, time, urllib.request
TOKEN = 'rt_' + base64.urlsafe_b64encode(secrets.token_bytes(32)).decode().rstrip('=')
PORT = 47998
def rpc(method, **params):
    req = urllib.request.Request('http://127.0.0.1:%d/rpc' % PORT,
        data=json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': method, 'params': params}).encode(),
        headers={'Content-Type': 'application/json', 'Authorization': 'Bearer ' + TOKEN})
    return json.loads(urllib.request.urlopen(req, timeout=300).read())
def ok(method, **params):
    r = rpc(method, **params); assert 'error' not in r, r; return r['result']
def rss_mb(pid):
    for line in open('/proc/%d/status' % pid):
        if line.startswith('VmRSS'): return int(line.split()[1]) / 1024
binary, out = sys.argv[1], sys.argv[2]
env = dict(os.environ, QT_QPA_PLATFORM='offscreen', XDG_CONFIG_HOME=out + '/cfg', XDG_DATA_HOME=out + '/data')
token_file = out + '/token'
with open(token_file, 'w') as handle:
    handle.write(TOKEN)
os.chmod(token_file, 0o600)
p = subprocess.Popen([binary, '-c', '--automation', '--automation-port', str(PORT),
                      '--automation-token-file', token_file, '--automation-folder', out], env=env,
                     stdout=open(out + '/hwapp.log', 'w'), stderr=subprocess.STDOUT)
try:
    for _ in range(200):
        try: ok('app_info'); break
        except Exception: time.sleep(0.1)
    devices = ok('list_devices')['devices']
    print('devices:', [(d['id'], d['name'], d['driver']) for d in devices])
    la = [d for d in devices if d['driver'] == 'fx2lafw'][0]

    for rate, count in ((1000000, 1000000), (24000000, 24000000)):
        t = time.time()
        c = ok('start_capture', device_id=la['id'], mode='timed', samplerate=rate, sample_count=count)['capture_id']
        w = ok('wait_capture', capture_id=c, timeout_ms=30000)
        raw = out + '/hw_%d.bin' % rate
        ok('export_raw_data', capture_id=c, path=raw, format='binary')
        data = open(raw, 'rb').read()
        print('timed %d Hz: finished=%s samples=%d of %d (%s) in %.1fs, file=%d bytes, distinct values=%s' % (
            rate, w['finished'], w['samples'], count, w['end_reason'], time.time() - t, len(data),
            sorted(set(data[:200000]))))
        ok('close_capture', capture_id=c)

    r = rpc('start_capture', device_id=la['id'], mode='timed', samplerate=12345, sample_count=100)
    print('bad samplerate ->', r['error']['data']['class'], '|', r['error']['message'][:90])

    base = rss_mb(p.pid)
    c = ok('start_capture', device_id=la['id'], mode='manual', samplerate=8000000, buffer_mb=16)['capture_id']
    readings = []
    for i in range(12):
        time.sleep(2.5)
        readings.append(round(rss_mb(p.pid) - base))
    w = ok('wait_capture', capture_id=c, timeout_ms=100)
    s = ok('stop_capture', capture_id=c)
    print('loop 8 MHz, 16 MB buffer, 30 s: still running=%s, total samples=%d (%.1f s of data), RSS growth MB over time=%s' % (
        not w['finished'], s['samples'], s['samples'] / 8e6, readings))
    raw = out + '/hw_loop.bin'
    ok('export_raw_data', capture_id=c, path=raw, format='binary')
    print('loop kept samples:', os.path.getsize(raw))
    ok('close_capture', capture_id=c)

    c = ok('start_capture', device_id=la['id'], mode='triggered', samplerate=1000000, buffer_mb=8,
           trigger={'type': 'pulse', 'channel': 'D0', 'polarity': 'low', 'min_us': 5, 'before_ms': 10, 'after_ms': 10})['capture_id']
    w = ok('wait_capture', capture_id=c, timeout_ms=3000)
    s = ok('stop_capture', capture_id=c)
    print('pulse trigger armed on an idle line: finished=%s after 3 s, samples at stop=%d' % (w['finished'], s['samples']))
    ok('close_capture', capture_id=c)

    c = ok('start_capture', device_id=la['id'], mode='triggered', samplerate=1000000, sample_count=10000,
           trigger={'type': 'simple', 'conditions': {'D0': 'falling'}})['capture_id']
    w = ok('wait_capture', capture_id=c, timeout_ms=3000)
    s = ok('stop_capture', capture_id=c)
    print('device trigger D0 falling on an idle line: finished=%s after 3 s, samples=%d' % (w['finished'], s['samples']))
    ok('close_capture', capture_id=c)

    c = ok('start_capture', device_id=la['id'], mode='triggered', samplerate=1000000, sample_count=10000,
           trigger={'type': 'simple', 'conditions': {'D0': 'high'}})['capture_id']
    w = ok('wait_capture', capture_id=c, timeout_ms=5000)
    print('device trigger D0 high (true at once): finished=%s samples=%d' % (w['finished'], w['samples']))
    ok('close_capture', capture_id=c)
    print('application still running:', p.poll() is None)
finally:
    p.kill(); p.wait()
