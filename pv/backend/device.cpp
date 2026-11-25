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

#include "device.hpp"

#include <QApplication>
#include <QDebug>

#include "error.hpp"

using std::shared_ptr;

namespace pv {
namespace backend {

std::vector<DeviceAction> Device::actions() const
{
	return std::vector<DeviceAction>();
}

void Device::run_action(const std::string &id)
{
	throw Error("The device has no action named " + id);
}

uint64_t Device::read_config(ConfigId id, uint64_t default_value) const
{
	const shared_ptr<ConfigItem> item = config_item(id);

	if (!item || !item->can_get()) {
		qWarning() << QApplication::tr("Querying config key %1 is not allowed")
			.arg(config_id_identifier(id));
		return default_value;
	}

	Glib::VariantBase value;
	try {
		value = item->get();
	} catch (const Error &e) {
		qWarning() << QApplication::tr("Querying config key %1 resulted in %2")
			.arg(QString::fromStdString(item->identifier()), e.what());
		return default_value;
	}

	return Glib::VariantBase::cast_dynamic<Glib::Variant<guint64>>(value).get();
}

} // namespace backend
} // namespace pv
