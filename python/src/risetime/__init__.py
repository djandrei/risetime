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

"""Client for the automation server of the Risetime logic analyzer."""

from .client import DEFAULT_PORT, INTERFACE_MAJOR, Client
from .errors import (DecoderError, DeviceError, DeviceMissing,
                     EventsUnavailable, ExportFailed, Forbidden,
                     InterfaceMismatch,
                     InvalidRequest, LoadFailed, OutOfMemory, RisetimeError,
                     Unauthorized)

__version__ = '0.1.3'

__all__ = ['Client', 'DEFAULT_PORT', 'INTERFACE_MAJOR', 'RisetimeError',
           'InvalidRequest', 'DeviceMissing', 'DeviceError', 'OutOfMemory',
           'LoadFailed', 'ExportFailed', 'DecoderError', 'Forbidden',
           'Unauthorized',
           'InterfaceMismatch', 'EventsUnavailable']
