import base64, json, os, secrets, subprocess, sys, time, urllib.request
TOKEN = 'rt_' + base64.urlsafe_b64encode(secrets.token_bytes(32)).decode().rstrip('=')
PORT = 47997
def rpc(method, **params):
    req = urllib.request.Request('http://127.0.0.1:%d/rpc' % PORT,
        data=json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': method, 'params': params}).encode(),
        headers={'Content-Type': 'application/json', 'Authorization': 'Bearer ' + TOKEN})
    return json.loads(urllib.request.urlopen(req, timeout=400).read())
def ok(method, **params):
    r = rpc(method, **params); assert 'error' not in r, r; return r['result']
def runs(data, bit):
    out = []; level = (data[0] >> bit) & 1; length = 0
    for x in data:
        b = (x >> bit) & 1
        if b == level: length += 1
        else: out.append((level, length)); level = b; length = 1
    out.append((level, length)); return out
binary, out = sys.argv[1], sys.argv[2]
env = dict(os.environ, QT_QPA_PLATFORM='offscreen', XDG_CONFIG_HOME=out + '/cfg', XDG_DATA_HOME=out + '/data')
token_file = out + '/token'
with open(token_file, 'w') as handle:
    handle.write(TOKEN)
os.chmod(token_file, 0o600)
p = subprocess.Popen([binary, '-c', '--automation', '--automation-port', str(PORT),
                      '--automation-token-file', token_file, '--automation-folder', out], env=env,
                     stdout=open(out + '/tapapp.log', 'w'), stderr=subprocess.STDOUT)
try:
    for _ in range(200):
        try: ok('app_info'); break
        except Exception: time.sleep(0.1)
    la = [d for d in ok('list_devices')['devices'] if d['driver'] == 'fx2lafw'][0]
    for phase, filters in (('A unfiltered', {}), ('B glitch filter 200 us on D0', {'D0': 0.0002})):
        params = dict(device_id=la['id'], mode='triggered', samplerate=1000000, buffer_mb=16,
            trigger={'type': 'pulse', 'channel': 'D0', 'polarity': 'low', 'min_us': 1000,
                     'before_ms': 200, 'after_ms': 800})
        if filters: params['glitch_filters'] = filters
        c = ok('start_capture', **params)['capture_id']
        print('phase %s: armed at %s, waiting up to 300 s for a low pulse of at least 1 ms on D0' % (
            phase, time.strftime('%H:%M:%S')), flush=True)
        w = ok('wait_capture', capture_id=c, timeout_ms=300000)
        if not w['finished']:
            ok('stop_capture', capture_id=c); ok('close_capture', capture_id=c)
            print('phase %s: no trigger within 300 s' % phase, flush=True)
            break
        raw = out + '/tap_%s.bin' % phase[0]
        ok('export_raw_data', capture_id=c, path=raw, format='binary')
        data = open(raw, 'rb').read()
        r = runs(data, 0)
        short = [n for level, n in r[1:-1] if n < 200]
        first_low = next((i for i, x in enumerate(data) if not x & 1), None)
        acc = 0; trig = None
        for level, n in r:
            if level == 0 and n >= 1000 and acc > 0: trig = acc + n; break
            acc += n
        print('phase %s: TRIGGERED. samples=%d (expected up to 1000000), first low at sample %s, '
              'end of first >=1 ms low pulse at sample %s (trigger should sit near 200000), '
              'level changes on D0=%d, runs shorter than 200 us=%d (shortest %s us)' % (
              phase, w['samples'], first_low, trig, len(r) - 1, len(short), min(short) if short else '-'), flush=True)
        ok('close_capture', capture_id=c)
        time.sleep(1)
finally:
    p.kill(); p.wait()
print('done', flush=True)
