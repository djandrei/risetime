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

#ifndef RISETIME_PV_BACKEND_BACKEND_HPP
#define RISETIME_PV_BACKEND_BACKEND_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glibmm/datetime.h>
#include <glibmm/variant.h>

#include <QString>

#include "channel.hpp"
#include "device.hpp"

class QSettings;

namespace pv {
namespace backend {

struct DriverInfo
{
	std::string name;
	std::string long_name;
};

struct FormatOption
{
	std::string id;
	std::string name;
	std::string description;
	Glib::VariantBase default_value;
	std::vector<Glib::VariantBase> values;
};

class FileFormat
{
public:
	virtual ~FileFormat() = default;

	virtual std::string name() const = 0;
	virtual std::string description() const = 0;
	virtual std::vector<std::string> extensions() const = 0;
	virtual std::vector<FormatOption> options() const = 0;
	virtual std::map<std::string, Glib::VariantBase> parse_options(
		const std::vector<std::string> &user_spec) const = 0;
};

class FileWriter
{
public:
	virtual ~FileWriter() = default;

	virtual void send_logic(const uint8_t *data, size_t data_size,
		unsigned int unit_size) = 0;
	virtual void send_analog(const std::shared_ptr<Channel> &channel,
		const float *data, size_t num_samples) = 0;
	virtual void end() = 0;
};

typedef std::function<void (int level, const QString &message)> LogCallback;

class Backend
{
public:
	virtual ~Backend() = default;

	virtual std::string name() const = 0;

	virtual std::vector<DriverInfo> drivers() const = 0;
	virtual std::vector<std::pair<std::string, std::string>> serial_ports(
		const std::string &driver) const = 0;
	virtual std::list<std::shared_ptr<Device>> scan(
		const std::string &driver,
		const std::vector<std::string> &options) = 0;
	virtual std::vector<std::string> superseded_drivers() const = 0;
	virtual void set_device_list_changed_callback(
		std::function<void ()> callback) = 0;

	virtual bool handles_file(const std::string &file_name) const = 0;
	virtual std::vector<std::pair<QString, QString>>
		session_file_filters() const = 0;

	virtual std::vector<std::shared_ptr<FileFormat>> input_formats() const = 0;
	virtual std::vector<std::shared_ptr<FileFormat>> output_formats() const = 0;
	virtual std::shared_ptr<FileFormat> input_format_match(
		const std::string &file_name) const = 0;

	virtual std::shared_ptr<Device> create_session_file(
		const std::string &file_name) = 0;
	virtual std::shared_ptr<Device> create_input_file(
		const std::string &file_name,
		const std::shared_ptr<FileFormat> &format,
		const std::map<std::string, Glib::VariantBase> &options) = 0;
	virtual std::shared_ptr<Device> restore_input_file(
		QSettings &settings) = 0;

	virtual std::shared_ptr<FileWriter> create_writer(
		const std::shared_ptr<FileFormat> &format,
		const std::string &file_name,
		const std::shared_ptr<Device> &device,
		const std::map<std::string, Glib::VariantBase> &options,
		uint64_t samplerate,
		const Glib::DateTime &start_time) = 0;

	virtual int log_level() const = 0;
	virtual void set_log_level(int level) = 0;
	virtual void set_log_callback(LogCallback callback) = 0;

	virtual std::vector<std::pair<QString, QString>> version_info() const = 0;
	virtual std::vector<QString> firmware_paths() const = 0;
	virtual std::vector<std::pair<QString, QString>> driver_list() const = 0;
};

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_BACKEND_HPP
