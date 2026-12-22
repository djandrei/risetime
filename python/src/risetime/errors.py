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

"""Errors of the Risetime client, one class per error class of the server."""


class RisetimeError(Exception):
    """An error of the server or of talking to it.

    error_class is the server's class ("invalid_request", ...) or None;
    code is the JSON-RPC error code or the HTTP status, if any."""

    def __init__(self, message, error_class=None, code=None):
        super().__init__(message)
        self.message = message
        self.error_class = error_class
        self.code = code


class InvalidRequest(RisetimeError):
    """The arguments were wrong (invalid_request)."""


class DeviceMissing(RisetimeError):
    """The device is not there (device_missing)."""


class DeviceError(RisetimeError):
    """The device failed (device_error)."""


class OutOfMemory(RisetimeError):
    """A capture ran out of memory (out_of_memory)."""


class LoadFailed(RisetimeError):
    """A file could not be loaded (load_failed)."""


class ExportFailed(RisetimeError):
    """A file could not be written (export_failed)."""


class DecoderError(RisetimeError):
    """A decoder failed or did not finish in time (decoder_error)."""


class Forbidden(RisetimeError):
    """The token does not allow this (forbidden)."""


class Unauthorized(RisetimeError):
    """The server refused the token (HTTP 401)."""


class InterfaceMismatch(RisetimeError):
    """The server speaks another major version of the interface."""


class EventsUnavailable(RisetimeError):
    """The server cannot stream events (built with Qt before 6.8)."""


ERROR_CLASSES = {
    'invalid_request': InvalidRequest,
    'device_missing': DeviceMissing,
    'device_error': DeviceError,
    'out_of_memory': OutOfMemory,
    'load_failed': LoadFailed,
    'export_failed': ExportFailed,
    'decoder_error': DecoderError,
    'forbidden': Forbidden,
}
