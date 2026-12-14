/*
 * This file is part of the Risetime project.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#ifndef RISETIME_PV_AUTOMATION_USBCHECK_HPP
#define RISETIME_PV_AUTOMATION_USBCHECK_HPP

#include <QJsonArray>
#include <QString>
#include <QStringList>

namespace pv {
namespace automation {

/// Folders where udev rules are installed, including those next to the
/// data folders of XDG_DATA_DIRS.
QStringList default_udev_rule_folders();

/**
 * USB devices attached to the computer (read from sysfs_root, normally
 * /sys/bus/usb/devices) whose vendor appears in the libsigrok or Risetime
 * udev rules found in rule_folders, but whose product does not: likely
 * instruments that no driver supports, such as a Saleae Logic Pro 8.
 * rules_found tells whether any such rules file was found. A best-effort
 * hint, for Linux.
 */
QJsonArray find_unsupported_usb(const QString &sysfs_root,
	const QStringList &rule_folders, bool &rules_found);

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_USBCHECK_HPP
