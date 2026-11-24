/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2012 Joel Holdsworth <joel@airwebreathe.org.uk>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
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

#include <cstdint>

#include <QDebug>

#include "device.hpp"

#include <pv/prop/bool.hpp>
#include <pv/prop/double.hpp>
#include <pv/prop/string.hpp>
#include <pv/prop/enum.hpp>
#include <pv/prop/int.hpp>

#include <pv/backend/error.hpp>
#include <pv/backend/strutil.hpp>

using boost::optional;

using std::function;
using std::pair;
using std::shared_ptr;
using std::string;
using std::vector;

using pv::backend::ConfigId;
using pv::backend::ConfigItem;
using pv::backend::Configurable;
using pv::backend::Error;

using pv::prop::Bool;
using pv::prop::Enum;
using pv::prop::Int;
using pv::prop::Property;

namespace pv {
namespace binding {

Device::Device(shared_ptr<Configurable> configurable) :
	configurable_(configurable)
{
	for (const shared_ptr<ConfigItem> &item : configurable->config_items()) {
		const ConfigId id = item->id();
		const QString descr = QString::fromStdString(item->description());

		if (!item->can_get() || !item->can_set()) {

			// Ignore common read-only keys
			if ((id == ConfigId::Continuous) || (id == ConfigId::TriggerMatch) ||
			    (id == ConfigId::Conn) || (id == ConfigId::SerialComm) || (id == ConfigId::NumLogicChannels) ||
			    (id == ConfigId::NumAnalogChannels) || (id == ConfigId::SessionFile) || (id == ConfigId::CaptureFile) ||
			    (id == ConfigId::CaptureUnitSize))
				continue;

			qDebug() << QString(tr("Note for device developers: Ignoring device configuration capability '%1' " \
				"as it is missing GET and/or SET")).arg(descr);
			continue;
		}

		const Property::Getter get = [&, item]() {
			return item->get(); };
		const Property::Setter set = [&, item](Glib::VariantBase value) {
			item->set(value);
			config_changed();
		};

		switch (id) {
		case ConfigId::Samplerate:
			// Sample rate values are not bound because they are shown
			// in the MainBar
			break;

		case ConfigId::CaptureRatio:
			bind_int(descr, "", "%", pair<int64_t, int64_t>(0, 100), get, set);
			break;

		case ConfigId::LimitFrames:
			// Value 0 means that there is no limit
			bind_int(descr, "", "", pair<int64_t, int64_t>(0, 1000000), get, set,
				tr("No Limit"));
			break;

		case ConfigId::PatternMode:
		case ConfigId::BufferSize:
		case ConfigId::TriggerSource:
		case ConfigId::TriggerSlope:
		case ConfigId::Coupling:
		case ConfigId::ClockEdge:
		case ConfigId::DataSource:
		case ConfigId::ExternalClockSource:
			bind_enum(descr, "", item, get, set);
			break;

		case ConfigId::Filter:
		case ConfigId::ExternalClock:
		case ConfigId::Rle:
		case ConfigId::PowerOff:
		case ConfigId::Averaging:
		case ConfigId::Continuous:
			bind_bool(descr, "", get, set);
			break;

		case ConfigId::Timebase:
			bind_enum(descr, "", item, get, set, print_timebase);
			break;

		case ConfigId::Vdiv:
			bind_enum(descr, "", item, get, set, print_vdiv);
			break;

		case ConfigId::VoltageThreshold:
			bind_enum(descr, "", item, get, set, print_voltage_threshold);
			break;

		case ConfigId::ProbeFactor:
			if (item->can_list())
				bind_enum(descr, "", item, get, set, print_probe_factor);
			else
				bind_int(descr, "", "", pair<int64_t, int64_t>(1, 500), get, set);
			break;

		case ConfigId::AvgSamples:
			if (item->can_list())
				bind_enum(descr, "", item, get, set, print_averages);
			else
				bind_int(descr, "", "", pair<int64_t, int64_t>(0, INT32_MAX), get, set);
			break;

		case ConfigId::BackendSpecific:
			bind_generic(descr, item, get, set);
			break;

		default:
			break;
		}
	}
}

void Device::bind_generic(const QString &name, shared_ptr<ConfigItem> item,
	Property::Getter getter, Property::Setter setter)
{
	const vector< pair<Glib::VariantBase, string> > named = item->named_values();

	if (!named.empty()) {
		vector< pair<Glib::VariantBase, QString> > values;
		for (const pair<Glib::VariantBase, string> &entry : named)
			values.emplace_back(entry.first, QString::fromStdString(entry.second));

		properties_.push_back(shared_ptr<Property>(new Enum(name, "", values,
			getter, setter)));
		return;
	}

	Glib::VariantBase value;
	try {
		value = item->get();
	} catch (Error& e) {
		qDebug() << "Error: Reading device key" << name << "failed!";
		return;
	}

	if (value.is_of_type(Glib::VariantType("b")))
		properties_.push_back(shared_ptr<Property>(new Bool(
			name, "", getter, setter)));
	else if (value.is_of_type(Glib::VariantType("d")))
		properties_.push_back(shared_ptr<Property>(new pv::prop::Double(
			name, "", 2, "", boost::none, boost::none, getter, setter)));
	else if (value.is_of_type(Glib::VariantType("s")))
		properties_.push_back(shared_ptr<Property>(new pv::prop::String(
			name, "", getter, setter)));
	else
		properties_.push_back(shared_ptr<Property>(new Int(
			name, "", "", boost::none, getter, setter)));
}

void Device::bind_bool(const QString &name, const QString &desc,
	Property::Getter getter, Property::Setter setter)
{
	assert(configurable_);
	properties_.push_back(shared_ptr<Property>(new Bool(
		name, desc, getter, setter)));
}

void Device::bind_enum(const QString &name, const QString &desc,
	shared_ptr<ConfigItem> item,
	Property::Getter getter,
	Property::Setter setter, function<QString (Glib::VariantBase)> printer)
{
	assert(configurable_);

	if (!item->can_list())
		return;

	try {
		Glib::VariantContainerBase gvar = item->list();
		Glib::VariantIter iter(gvar);

		vector< pair<Glib::VariantBase, QString> > values;
		while ((iter.next_value(gvar)))
			values.emplace_back(gvar, printer(gvar));

		properties_.push_back(shared_ptr<Property>(new Enum(name, desc, values,
			getter, setter)));

	} catch (Error& e) {
		qDebug() << "Error: Listing device key" << name << "failed!";
		return;
	}
}

void Device::bind_int(const QString &name, const QString &desc, QString suffix,
	optional< pair<int64_t, int64_t> > range, Property::Getter getter,
	Property::Setter setter, QString special_value_text)
{
	assert(configurable_);

	properties_.push_back(shared_ptr<Property>(new Int(name, desc, suffix,
		range, getter, setter, special_value_text)));
}

QString Device::print_timebase(Glib::VariantBase gvar)
{
	uint64_t p, q;
	g_variant_get(gvar.gobj(), "(tt)", &p, &q);
	return backend::period_string(p, q);
}

QString Device::print_vdiv(Glib::VariantBase gvar)
{
	uint64_t p, q;
	g_variant_get(gvar.gobj(), "(tt)", &p, &q);
	return backend::voltage_string(p, q);
}

QString Device::print_voltage_threshold(Glib::VariantBase gvar)
{
	gdouble lo, hi;
	g_variant_get(gvar.gobj(), "(dd)", &lo, &hi);
	return QString("L<%1V H>%2V").arg(lo, 0, 'f', 1).arg(hi, 0, 'f', 1);
}

QString Device::print_probe_factor(Glib::VariantBase gvar)
{
	uint64_t factor;
	factor = g_variant_get_uint64(gvar.gobj());
	return QString("%1x").arg(factor);
}

QString Device::print_averages(Glib::VariantBase gvar)
{
	uint64_t avg;
	avg = g_variant_get_uint64(gvar.gobj());
	return QString("%1").arg(avg);
}

}  // namespace binding
}  // namespace pv
