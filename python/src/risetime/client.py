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

"""The client of Risetime's automation server (JSON-RPC at /rpc)."""

import contextlib
import functools
import http.client
import json
import os
import time

from .errors import (ERROR_CLASSES, EventsUnavailable, InterfaceMismatch,
                     RisetimeError, Unauthorized)

DEFAULT_PORT = 47810
INTERFACE_MAJOR = 2


def _read_token_file(path):
    with open(path) as handle:
        token = handle.read().strip()
    if not token:
        raise RisetimeError('The token file %s is empty.' % path)
    return token


class Client:
    """A connection to a running Risetime.

    The token is the first of: token, token_file, the environment variables
    RISETIME_TOKEN and RISETIME_TOKEN_FILE. The port is port, RISETIME_PORT
    or 47810. Connecting calls app_info and refuses a server whose interface
    has another major version."""

    def __init__(self, token=None, token_file=None, port=None,
                 host='127.0.0.1', timeout=120):
        if token is None and token_file is not None:
            token = _read_token_file(token_file)
        if token is None:
            token = os.environ.get('RISETIME_TOKEN') or None
        if token is None and os.environ.get('RISETIME_TOKEN_FILE'):
            token = _read_token_file(os.environ['RISETIME_TOKEN_FILE'])
        if token is None:
            raise RisetimeError('No token: give token or token_file, or set '
                                'RISETIME_TOKEN or RISETIME_TOKEN_FILE.')
        if port is None:
            port = int(os.environ.get('RISETIME_PORT', DEFAULT_PORT))

        self.token = token
        self.host = host
        self.port = port
        self.timeout = timeout
        self._next_id = 1

        self.info = self.call('app_info')
        version = self.info.get('interface_version', '')
        if version.split('.')[0] != str(INTERFACE_MAJOR):
            raise InterfaceMismatch(
                'The server has interface version %s; this client needs %d.x.'
                % (version, INTERFACE_MAJOR))

    def _connection(self, timeout=None):
        return http.client.HTTPConnection(
            self.host, self.port,
            timeout=self.timeout if timeout is None else timeout)

    def _headers(self):
        return {'Authorization': 'Bearer ' + self.token,
                'Host': '%s:%d' % (self.host, self.port)}

    def call(self, name, **params):
        """Runs a command and returns its result; raises a RisetimeError
        subclass when the server reports an error."""
        message = {'jsonrpc': '2.0', 'id': self._next_id, 'method': name,
                   'params': params}
        self._next_id += 1
        headers = dict(self._headers(), **{'Content-Type': 'application/json'})

        connection = self._connection()
        try:
            connection.request('POST', '/rpc', body=json.dumps(message),
                               headers=headers)
            response = connection.getresponse()
            body = response.read()
        finally:
            connection.close()

        if response.status == 401:
            raise Unauthorized(body.decode(errors='replace').strip(),
                               code=401)
        if response.status != 200:
            raise RisetimeError('HTTP %d: %s' % (
                response.status, body.decode(errors='replace').strip()),
                code=response.status)

        reply = json.loads(body)
        if 'error' in reply:
            error = reply['error']
            error_class = (error.get('data') or {}).get('class')
            raise ERROR_CLASSES.get(error_class, RisetimeError)(
                error.get('message', ''), error_class, error.get('code'))
        return reply['result']

    def __getattr__(self, name):
        if name.startswith('_'):
            raise AttributeError(name)
        return functools.partial(self.call, name)

    @contextlib.contextmanager
    def capture(self, **params):
        """Starts a capture (start_capture's arguments) and gives its id;
        closes it on leaving, unless it was closed already."""
        capture_id = self.call('start_capture', **params)['capture_id']
        try:
            yield capture_id
        finally:
            if self.call('capture_status',
                         capture_id=capture_id)['state'] != 'closed':
                self.call('close_capture', capture_id=capture_id)

    def wait(self, capture_id, until='ended', timeout=None):
        """Calls wait_capture until the capture has ended (until="ended") or
        its trigger has fired (until="triggered"), and returns the last
        result. timeout, in seconds, raises TimeoutError when it passes."""
        started = time.monotonic()
        while True:
            result = self.call('wait_capture', capture_id=capture_id,
                               until=until)
            if result['finished']:
                return result
            if until == 'triggered' and result.get('trigger_state') != 'armed':
                return result
            if timeout is not None and time.monotonic() - started > timeout:
                raise TimeoutError('Capture %d did not reach %s in %s s.'
                                   % (capture_id, until, timeout))

    def events(self):
        """Yields the server's events as (type, data) pairs, starting with
        ("ready", ...); runs until the caller stops iterating."""
        if not self.info.get('features', {}).get('events'):
            raise EventsUnavailable('This Risetime cannot stream events; it '
                                    'needs a build with Qt 6.8 or later.')
        connection = self._connection(timeout=None)
        try:
            connection.request('GET', '/events', headers=self._headers())
            response = connection.getresponse()
            if response.status == 401:
                raise Unauthorized(response.read().decode(errors='replace'),
                                   code=401)
            if response.status != 200:
                raise RisetimeError('HTTP %d: %s' % (
                    response.status,
                    response.read().decode(errors='replace').strip()),
                    code=response.status)
            kind, data = None, None
            while True:
                line = response.readline()
                if not line:
                    return
                line = line.decode().rstrip('\n')
                if line.startswith(':'):
                    continue
                if line.startswith('event: '):
                    kind = line[7:]
                elif line.startswith('data: '):
                    data = json.loads(line[6:])
                elif line == '' and kind is not None:
                    yield kind, data
                    kind, data = None, None
        finally:
            connection.close()
