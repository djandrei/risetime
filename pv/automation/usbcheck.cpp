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

#include "usbcheck.hpp"

#include <set>

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QRegularExpression>

namespace pv {
namespace automation {

QStringList default_udev_rule_folders()
{
	QStringList folders = {"/etc/udev/rules.d", "/run/udev/rules.d",
		"/usr/lib/udev/rules.d", "/lib/udev/rules.d",
		"/usr/local/lib/udev/rules.d"};

	for (const QString &data : qEnvironmentVariable("XDG_DATA_DIRS")
		.split(':', Qt::SkipEmptyParts))
		folders << QDir::cleanPath(data + "/../lib/udev/rules.d");

	folders.removeDuplicates();
	return folders;
}

static QString read_attribute(const QString &device, const QString &name)
{
	QFile file(device + "/" + name);
	if (!file.open(QIODevice::ReadOnly))
		return QString();
	return QString::fromUtf8(file.readAll()).trimmed();
}

QJsonArray find_unsupported_usb(const QString &sysfs_root,
	const QStringList &rule_folders, bool &rules_found)
{
	static const QRegularExpression rule(
		"ATTRS\\{idVendor\\}==\"([0-9a-fA-F]{4})\".*"
		"ATTRS\\{idProduct\\}==\"([0-9a-fA-F]{4})\"");

	std::set<QString> vendors, products;
	rules_found = false;

	for (const QString &folder : rule_folders)
		for (const QFileInfo &info : QDir(folder).entryInfoList(
			{"*sigrok*.rules", "*risetime*.rules"}, QDir::Files)) {
			QFile file(info.filePath());
			if (!file.open(QIODevice::ReadOnly))
				continue;
			rules_found = true;
			for (const QString &line : QString::fromUtf8(file.readAll()).split('\n')) {
				const QRegularExpressionMatch match = rule.match(line);
				if (!match.hasMatch())
					continue;
				const QString vendor = match.captured(1).toLower();
				vendors.insert(vendor);
				products.insert(vendor + ":" + match.captured(2).toLower());
			}
		}

	QJsonArray result;
	for (const QFileInfo &device : QDir(sysfs_root).entryInfoList(
		QDir::Dirs | QDir::NoDotAndDotDot)) {
		const QString vendor = read_attribute(device.filePath(), "idVendor").toLower();
		const QString product = read_attribute(device.filePath(), "idProduct").toLower();
		if (vendor.isEmpty() || product.isEmpty())
			continue;
		if (!vendors.count(vendor) || products.count(vendor + ":" + product))
			continue;

		QJsonObject entry;
		entry["usb_id"] = vendor + ":" + product;
		entry["manufacturer"] = read_attribute(device.filePath(), "manufacturer");
		entry["product"] = read_attribute(device.filePath(), "product");
		entry["bus_path"] = device.fileName();
		entry["reason"] = QString("The vendor %1 makes instruments that "
			"libsigrok supports, but this product %2 is in no installed rules "
			"file, so no driver supports it.").arg(vendor, product);
		result.append(entry);
	}

	return result;
}

} // namespace automation
} // namespace pv
