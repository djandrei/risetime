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

#ifndef RISETIME_PV_BACKEND_CONFIG_HPP
#define RISETIME_PV_BACKEND_CONFIG_HPP

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glibmm/variant.h>

namespace pv {
namespace backend {

enum class ConfigId {
	Unknown,
	BackendSpecific,
	Samplerate,
	CaptureRatio,
	LimitSamples,
	LimitFrames,
	PatternMode,
	BufferSize,
	TriggerSource,
	TriggerSlope,
	Coupling,
	ClockEdge,
	DataSource,
	ExternalClockSource,
	Filter,
	ExternalClock,
	Rle,
	PowerOff,
	Averaging,
	Continuous,
	Timebase,
	Vdiv,
	VoltageThreshold,
	ProbeFactor,
	AvgSamples,
	TriggerMatch,
	Conn,
	SerialComm,
	NumLogicChannels,
	NumAnalogChannels,
	SessionFile,
	CaptureFile,
	CaptureUnitSize
};

const char* config_id_identifier(ConfigId id);

class ConfigItem
{
public:
	virtual ~ConfigItem() = default;

	virtual ConfigId id() const = 0;
	virtual std::string identifier() const = 0;
	virtual std::string description() const = 0;

	virtual bool can_get() const = 0;
	virtual bool can_set() const = 0;
	virtual bool can_list() const = 0;

	virtual Glib::VariantBase get() const = 0;
	virtual void set(const Glib::VariantBase &value) = 0;
	virtual Glib::VariantContainerBase list() const = 0;

	virtual std::vector<std::pair<Glib::VariantBase, std::string>>
		named_values() const;
};

class Configurable
{
public:
	virtual ~Configurable() = default;

	virtual std::vector<std::shared_ptr<ConfigItem>> config_items() const = 0;

	std::shared_ptr<ConfigItem> config_item(ConfigId id) const;

	bool config_can_get(ConfigId id) const;
	bool config_can_set(ConfigId id) const;
	bool config_can_list(ConfigId id) const;

	Glib::VariantBase config_get(ConfigId id) const;
	void config_set(ConfigId id, const Glib::VariantBase &value) const;
	Glib::VariantContainerBase config_list(ConfigId id) const;
};

bool numeric_value(const Glib::VariantBase &value, double &number);

Glib::VariantBase numeric_variant_like(const Glib::VariantBase &current,
	double number);

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_CONFIG_HPP
