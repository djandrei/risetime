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

#ifndef RISETIME_PV_BACKEND_DEVICE_HPP
#define RISETIME_PV_BACKEND_DEVICE_HPP

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "channel.hpp"
#include "config.hpp"
#include "datasink.hpp"
#include "trigger.hpp"

class QSettings;

namespace pv {

class DeviceManager;

namespace backend {

class Backend;

enum class Capability {
	MultiMode,
	StageTrigger,
	SerialTrigger,
	AnalogTrigger,
	StreamMode,
	ContinuousCapture,
	Calibration
};

enum class DeviceKind {
	Hardware,
	SessionFile,
	InputFile
};

struct DeviceAction
{
	std::string id;
	std::string name;
};

struct DeviceMode
{
	int id;
	std::string name;
};

class Device : public Configurable
{
public:
	virtual Backend* backend() const = 0;
	virtual DeviceKind kind() const = 0;

	virtual std::string full_name() const = 0;
	virtual std::string display_name(
		const DeviceManager &device_manager) const = 0;

	virtual std::string driver_name() const = 0;
	virtual std::map<std::string, std::string> info() const = 0;

	virtual std::string file_name() const = 0;
	virtual void save_meta_to_settings(QSettings &settings) = 0;

	virtual void open() = 0;
	virtual void close() = 0;
	virtual void start() = 0;
	virtual void run() = 0;
	virtual void stop() = 0;

	virtual bool is_valid() const = 0;

	virtual std::vector<std::shared_ptr<Channel>> channels() const = 0;
	virtual std::vector<std::shared_ptr<ChannelGroup>> channel_groups() const = 0;

	virtual std::set<Capability> capabilities() const = 0;

	virtual std::vector<TriggerMatch> trigger_matches() const = 0;
	virtual TriggerSpec trigger() const = 0;
	virtual void set_trigger(const TriggerSpec &spec) = 0;

	virtual void set_data_sink(DataSink *sink) = 0;

	virtual bool set_continuous(bool enable) = 0;

	virtual std::vector<DeviceAction> actions() const;
	virtual void run_action(const std::string &id);

	virtual std::vector<DeviceMode> modes() const = 0;
	virtual int mode() const = 0;
	virtual void set_mode(int id) = 0;

	uint64_t read_config(ConfigId id, uint64_t default_value = 0) const;
};

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_DEVICE_HPP
