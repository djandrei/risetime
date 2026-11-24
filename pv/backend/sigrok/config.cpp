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

#include "internal.hpp"

using std::make_shared;
using std::shared_ptr;
using std::string;
using std::vector;

namespace pv {
namespace backend {
namespace sigrok {

static ConfigId config_id_from_key(const ::sigrok::ConfigKey *key)
{
	switch (key->id()) {
	case SR_CONF_SAMPLERATE: return ConfigId::Samplerate;
	case SR_CONF_CAPTURE_RATIO: return ConfigId::CaptureRatio;
	case SR_CONF_LIMIT_SAMPLES: return ConfigId::LimitSamples;
	case SR_CONF_LIMIT_FRAMES: return ConfigId::LimitFrames;
	case SR_CONF_PATTERN_MODE: return ConfigId::PatternMode;
	case SR_CONF_BUFFERSIZE: return ConfigId::BufferSize;
	case SR_CONF_TRIGGER_SOURCE: return ConfigId::TriggerSource;
	case SR_CONF_TRIGGER_SLOPE: return ConfigId::TriggerSlope;
	case SR_CONF_COUPLING: return ConfigId::Coupling;
	case SR_CONF_CLOCK_EDGE: return ConfigId::ClockEdge;
	case SR_CONF_DATA_SOURCE: return ConfigId::DataSource;
	case SR_CONF_EXTERNAL_CLOCK_SOURCE: return ConfigId::ExternalClockSource;
	case SR_CONF_FILTER: return ConfigId::Filter;
	case SR_CONF_EXTERNAL_CLOCK: return ConfigId::ExternalClock;
	case SR_CONF_RLE: return ConfigId::Rle;
	case SR_CONF_POWER_OFF: return ConfigId::PowerOff;
	case SR_CONF_AVERAGING: return ConfigId::Averaging;
	case SR_CONF_CONTINUOUS: return ConfigId::Continuous;
	case SR_CONF_TIMEBASE: return ConfigId::Timebase;
	case SR_CONF_VDIV: return ConfigId::Vdiv;
	case SR_CONF_VOLTAGE_THRESHOLD: return ConfigId::VoltageThreshold;
	case SR_CONF_PROBE_FACTOR: return ConfigId::ProbeFactor;
	case SR_CONF_AVG_SAMPLES: return ConfigId::AvgSamples;
	case SR_CONF_TRIGGER_MATCH: return ConfigId::TriggerMatch;
	case SR_CONF_CONN: return ConfigId::Conn;
	case SR_CONF_SERIALCOMM: return ConfigId::SerialComm;
	case SR_CONF_NUM_LOGIC_CHANNELS: return ConfigId::NumLogicChannels;
	case SR_CONF_NUM_ANALOG_CHANNELS: return ConfigId::NumAnalogChannels;
	case SR_CONF_SESSIONFILE: return ConfigId::SessionFile;
	case SR_CONF_CAPTUREFILE: return ConfigId::CaptureFile;
	case SR_CONF_CAPTURE_UNITSIZE: return ConfigId::CaptureUnitSize;
	default: return ConfigId::Unknown;
	}
}

SigrokConfigItem::SigrokConfigItem(
	shared_ptr<::sigrok::Configurable> configurable,
	const ::sigrok::ConfigKey *key) :
	configurable_(configurable),
	key_(key)
{
	const auto capabilities = configurable_->config_capabilities(key_);
	can_get_ = capabilities.count(::sigrok::Capability::GET);
	can_set_ = capabilities.count(::sigrok::Capability::SET);
	can_list_ = capabilities.count(::sigrok::Capability::LIST);
}

ConfigId SigrokConfigItem::id() const
{
	return config_id_from_key(key_);
}

string SigrokConfigItem::identifier() const
{
	return key_->identifier();
}

string SigrokConfigItem::description() const
{
	try {
		return key_->description();
	} catch (::sigrok::Error&) {
		return key_->name();
	}
}

bool SigrokConfigItem::can_get() const
{
	return can_get_;
}

bool SigrokConfigItem::can_set() const
{
	return can_set_;
}

bool SigrokConfigItem::can_list() const
{
	return can_list_;
}

Glib::VariantBase SigrokConfigItem::get() const
{
	try {
		return configurable_->config_get(key_);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokConfigItem::set(const Glib::VariantBase &value)
{
	try {
		configurable_->config_set(key_, value);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

Glib::VariantContainerBase SigrokConfigItem::list() const
{
	try {
		return configurable_->config_list(key_);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

vector<shared_ptr<ConfigItem>> make_config_items(
	shared_ptr<::sigrok::Configurable> configurable)
{
	vector<shared_ptr<ConfigItem>> items;

	if (!configurable)
		return items;

	try {
		for (const ::sigrok::ConfigKey *key : configurable->config_keys())
			items.push_back(make_shared<SigrokConfigItem>(configurable, key));
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}

	return items;
}

} // namespace sigrok
} // namespace backend
} // namespace pv
