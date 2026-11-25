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

#include "config.hpp"

#include "error.hpp"

using std::shared_ptr;

namespace pv {
namespace backend {

const char* config_id_identifier(ConfigId id)
{
	switch (id) {
	case ConfigId::Samplerate: return "samplerate";
	case ConfigId::CaptureRatio: return "captureratio";
	case ConfigId::LimitSamples: return "limit_samples";
	case ConfigId::LimitFrames: return "limit_frames";
	case ConfigId::PatternMode: return "pattern";
	case ConfigId::BufferSize: return "buffersize";
	case ConfigId::TriggerSource: return "triggersource";
	case ConfigId::TriggerSlope: return "triggerslope";
	case ConfigId::Coupling: return "coupling";
	case ConfigId::ClockEdge: return "clock_edge";
	case ConfigId::DataSource: return "data_source";
	case ConfigId::ExternalClockSource: return "external_clock_source";
	case ConfigId::Filter: return "filter";
	case ConfigId::ExternalClock: return "external_clock";
	case ConfigId::Rle: return "rle";
	case ConfigId::PowerOff: return "poweroff";
	case ConfigId::Averaging: return "averaging";
	case ConfigId::Continuous: return "continuous";
	case ConfigId::Timebase: return "timebase";
	case ConfigId::Vdiv: return "vdiv";
	case ConfigId::VoltageThreshold: return "voltage_threshold";
	case ConfigId::ProbeFactor: return "probe_factor";
	case ConfigId::AvgSamples: return "avg_samples";
	case ConfigId::TriggerMatch: return "triggermatch";
	case ConfigId::Conn: return "conn";
	case ConfigId::SerialComm: return "serialcomm";
	case ConfigId::NumLogicChannels: return "logic_channels";
	case ConfigId::NumAnalogChannels: return "analog_channels";
	case ConfigId::SessionFile: return "sessionfile";
	case ConfigId::CaptureFile: return "capturefile";
	case ConfigId::CaptureUnitSize: return "capture_unitsize";
	default: return "unknown";
	}
}

std::vector<std::pair<Glib::VariantBase, std::string>>
ConfigItem::named_values() const
{
	return std::vector<std::pair<Glib::VariantBase, std::string>>();
}

shared_ptr<ConfigItem> Configurable::config_item(ConfigId id) const
{
	for (const shared_ptr<ConfigItem> &item : config_items())
		if (item->id() == id)
			return item;

	return nullptr;
}

bool Configurable::config_can_get(ConfigId id) const
{
	const shared_ptr<ConfigItem> item = config_item(id);
	return item && item->can_get();
}

bool Configurable::config_can_set(ConfigId id) const
{
	const shared_ptr<ConfigItem> item = config_item(id);
	return item && item->can_set();
}

bool Configurable::config_can_list(ConfigId id) const
{
	const shared_ptr<ConfigItem> item = config_item(id);
	return item && item->can_list();
}

static shared_ptr<ConfigItem> require_item(const Configurable &configurable,
	ConfigId id)
{
	const shared_ptr<ConfigItem> item = configurable.config_item(id);
	if (!item)
		throw Error("Configuration key is not available");
	return item;
}

Glib::VariantBase Configurable::config_get(ConfigId id) const
{
	return require_item(*this, id)->get();
}

void Configurable::config_set(ConfigId id, const Glib::VariantBase &value) const
{
	require_item(*this, id)->set(value);
}

Glib::VariantContainerBase Configurable::config_list(ConfigId id) const
{
	return require_item(*this, id)->list();
}

bool numeric_value(const Glib::VariantBase &value, double &number)
{
	GVariant *const v = const_cast<GVariant*>(value.gobj());
	if (!v)
		return false;

	const GVariantClass type = g_variant_classify(v);
	switch (type) {
	case G_VARIANT_CLASS_BYTE: number = g_variant_get_byte(v); return true;
	case G_VARIANT_CLASS_INT16: number = g_variant_get_int16(v); return true;
	case G_VARIANT_CLASS_UINT16: number = g_variant_get_uint16(v); return true;
	case G_VARIANT_CLASS_INT32: number = g_variant_get_int32(v); return true;
	case G_VARIANT_CLASS_UINT32: number = g_variant_get_uint32(v); return true;
	case G_VARIANT_CLASS_INT64: number = (double)g_variant_get_int64(v); return true;
	case G_VARIANT_CLASS_UINT64: number = (double)g_variant_get_uint64(v); return true;
	case G_VARIANT_CLASS_DOUBLE: number = g_variant_get_double(v); return true;
	default: return false;
	}
}

Glib::VariantBase numeric_variant_like(const Glib::VariantBase &current,
	double number)
{
	GVariant *const v = const_cast<GVariant*>(current.gobj());
	if (!v)
		throw Error("The option has no value to take the type from");

	GVariant *result = nullptr;
	switch (g_variant_classify(v)) {
	case G_VARIANT_CLASS_BYTE: result = g_variant_new_byte((guint8)number); break;
	case G_VARIANT_CLASS_INT16: result = g_variant_new_int16((gint16)number); break;
	case G_VARIANT_CLASS_UINT16: result = g_variant_new_uint16((guint16)number); break;
	case G_VARIANT_CLASS_INT32: result = g_variant_new_int32((gint32)number); break;
	case G_VARIANT_CLASS_UINT32: result = g_variant_new_uint32((guint32)number); break;
	case G_VARIANT_CLASS_INT64: result = g_variant_new_int64((gint64)number); break;
	case G_VARIANT_CLASS_UINT64: result = g_variant_new_uint64((guint64)number); break;
	case G_VARIANT_CLASS_DOUBLE: result = g_variant_new_double(number); break;
	default: throw Error("The option is not a number");
	}

	return Glib::VariantBase(result, false);
}

} // namespace backend
} // namespace pv
