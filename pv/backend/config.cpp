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

} // namespace backend
} // namespace pv
