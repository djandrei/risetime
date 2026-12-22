##
## This file is part of the Risetime project.
##
## This program is free software; you can redistribute it and/or modify
## it under the terms of the GNU General Public License as published by
## the Free Software Foundation; either version 3 of the License, or
## (at your option) any later version.
##
## This program is distributed in the hope that it will be useful,
## but WITHOUT ANY WARRANTY; without even the implied warranty of
## MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
## GNU General Public License for more details.
##
## You should have received a copy of the GNU General Public License
## along with this program; if not, see <http://www.gnu.org/licenses/>.
##

"""Tests of the client against a built Risetime, given by RISETIME_BINARY.
Risetime runs with its own settings folder and port, so a Risetime of the
owner is not touched."""

import http.server
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'src'))

import risetime  # noqa: E402

BINARY = os.environ.get('RISETIME_BINARY')


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


@unittest.skipUnless(BINARY, 'set RISETIME_BINARY to a built risetime')
class ClientTest(unittest.TestCase):

    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        config = os.path.join(cls.work.name, 'config')
        os.makedirs(os.path.join(config, 'Risetime'))
        cls.port = free_port()
        with open(os.path.join(config, 'Risetime', 'Risetime.conf'), 'w') as f:
            f.write('[Automation]\nport=%d\n' % cls.port)
        cls.environment = dict(os.environ, XDG_CONFIG_HOME=config,
                               QT_QPA_PLATFORM='offscreen')

        def create(name, scopes):
            return subprocess.run(
                [BINARY, '--create-token', name, '--token-folder',
                 cls.work.name, '--token-scopes', scopes],
                env=cls.environment, check=True, capture_output=True,
                text=True).stdout.strip()

        cls.token = create('python tests', 'read,capture,files')
        cls.read_only = create('python tests, read only', 'read')

        cls.process = subprocess.Popen(
            [BINARY, '-c', '-D', '-d', 'demo'], env=cls.environment,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(200):
            with socket.socket() as s:
                if s.connect_ex(('127.0.0.1', cls.port)) == 0:
                    break
            if cls.process.poll() is not None:
                raise RuntimeError('risetime exited')
            time.sleep(0.1)
        cls.client = risetime.Client(token=cls.token, port=cls.port)
        devices = cls.client.list_devices()['devices']
        cls.demo = [d for d in devices if d['is_demo']][0]['id']

    @classmethod
    def tearDownClass(cls):
        cls.process.terminate()
        try:
            cls.process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            cls.process.kill()
            cls.process.wait()
        cls.work.cleanup()

    def test_calls(self):
        self.assertEqual(self.client.info['interface_version'].split('.')[0], '2')
        self.assertEqual(self.client.app_info()['application'], 'Risetime')
        self.assertEqual(self.client.call('app_info')['instance_id'],
                         self.client.info['instance_id'])

    def test_token_sources(self):
        saved = dict(os.environ)
        try:
            for name in ('RISETIME_TOKEN', 'RISETIME_TOKEN_FILE', 'RISETIME_PORT'):
                os.environ.pop(name, None)
            with self.assertRaises(risetime.RisetimeError):
                risetime.Client(port=self.port)

            os.environ['RISETIME_TOKEN'] = self.token
            os.environ['RISETIME_PORT'] = str(self.port)
            self.assertEqual(risetime.Client().port, self.port)

            path = os.path.join(self.work.name, 'token')
            with open(path, 'w') as f:
                f.write(self.token + '\n')
            del os.environ['RISETIME_TOKEN']
            os.environ['RISETIME_TOKEN_FILE'] = path
            self.assertEqual(risetime.Client().token, self.token)
            self.assertEqual(risetime.Client(token_file=path).token, self.token)
        finally:
            os.environ.clear()
            os.environ.update(saved)

        with self.assertRaises(risetime.Unauthorized):
            risetime.Client(token='rt_' + 'x' * 43, port=self.port)

    def test_errors(self):
        with self.assertRaises(risetime.InvalidRequest) as caught:
            self.client.close_capture(capture_id=999999)
        self.assertEqual(caught.exception.error_class, 'invalid_request')
        self.assertIn('capture_id', caught.exception.message)

        with self.assertRaises(risetime.DeviceMissing):
            self.client.start_capture(device_id='nothing', mode='timed',
                                      sample_count=100)

        limited = risetime.Client(token=self.read_only, port=self.port)
        with self.assertRaises(risetime.Forbidden):
            limited.start_capture(device_id=self.demo, mode='timed',
                                  sample_count=100)

        self.assertTrue(issubclass(risetime.Forbidden, risetime.RisetimeError))

        # A decoder that fails while decoding (a baud rate of 0).
        with self.client.capture(device_id=self.demo, mode='timed',
                                 samplerate=1000000, sample_count=10000) as cap:
            self.client.wait(cap)
            decoder = self.client.add_decoder(
                capture_id=cap, decoder='uart', channels={'rx': 'D0'},
                options={'baudrate': 0})['decoder_id']
            with self.assertRaises(risetime.DecoderError) as caught:
                self.client.get_decoder_text(capture_id=cap,
                                             decoder_id=decoder)
            self.assertEqual(caught.exception.error_class, 'decoder_error')

    def test_capture(self):
        with self.client.capture(device_id=self.demo, mode='timed',
                                 samplerate=1000000, sample_count=200000) as cap:
            result = self.client.wait(cap)
            self.assertTrue(result['finished'])
            self.assertEqual(result['state'], 'ended')
        self.assertEqual(self.client.capture_status(capture_id=cap)['state'],
                         'closed')

        # A capture closed inside the block is not closed again.
        with self.client.capture(device_id=self.demo, mode='timed',
                                 samplerate=1000000, sample_count=1000) as cap:
            self.client.wait(cap)
            self.client.close_capture(capture_id=cap)

        # The capture is closed also when the block fails.
        with self.assertRaises(KeyError):
            with self.client.capture(device_id=self.demo, mode='timed',
                                     samplerate=1000000,
                                     sample_count=1000) as cap:
                raise KeyError('inside')
        self.assertEqual(self.client.capture_status(capture_id=cap)['state'],
                         'closed')

    def test_events(self):
        if not self.client.info.get('features', {}).get('events'):
            self.skipTest('this Risetime has no events (Qt before 6.8)')
        events = self.client.events()
        kind, data = next(events)
        self.assertEqual(kind, 'ready')
        self.assertEqual(data['interface_version'],
                         self.client.info['interface_version'])

        with self.client.capture(device_id=self.demo, mode='timed',
                                 samplerate=1000000, sample_count=1000) as cap:
            self.client.wait(cap)
        seen = []
        for kind, data in events:
            if data.get('capture_id') == cap:
                seen.append((kind, data))
            if kind == 'capture_closed' and data['capture_id'] == cap:
                break
        events.close()
        kinds = [kind for kind, _ in seen]
        self.assertEqual(kinds[0], 'capture_started')
        self.assertEqual(kinds[-1], 'capture_closed')
        self.assertIn('ended', [d.get('state') for k, d in seen
                                if k == 'capture_state'])


class InterfaceCheckTest(unittest.TestCase):
    """A server with another major version is refused."""

    def test_other_major_version(self):
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                self.rfile.read(int(self.headers['Content-Length']))
                body = json.dumps({'jsonrpc': '2.0', 'id': 1, 'result': {
                    'interface_version': '3.0.0'}}).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        server = http.server.HTTPServer(('127.0.0.1', 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with self.assertRaises(risetime.InterfaceMismatch):
                risetime.Client(token='rt_x', port=server.server_address[1])
        finally:
            server.shutdown()
            server.server_close()


if __name__ == '__main__':
    unittest.main()
