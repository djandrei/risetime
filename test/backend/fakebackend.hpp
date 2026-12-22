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

#ifndef RISETIME_TEST_BACKEND_FAKEBACKEND_HPP
#define RISETIME_TEST_BACKEND_FAKEBACKEND_HPP

#include <atomic>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>

namespace pv {
namespace test {

class FakeConfigItem : public backend::ConfigItem
{
public:
	FakeConfigItem(backend::ConfigId id, const std::string &identifier,
		const Glib::VariantBase &value,
		const std::vector<uint64_t> &list_values = std::vector<uint64_t>());

	backend::ConfigId id() const override;
	std::string identifier() const override;
	std::string description() const override;

	bool can_get() const override;
	bool can_set() const override;
	bool can_list() const override;

	Glib::VariantBase get() const override;
	void set(const Glib::VariantBase &value) override;
	Glib::VariantContainerBase list() const override;

private:
	backend::ConfigId id_;
	std::string identifier_;
	Glib::VariantBase value_;
	std::vector<uint64_t> list_values_;
};

class FakeChannel : public backend::Channel
{
public:
	FakeChannel(const std::string &name, unsigned int index,
		backend::ChannelType type);

	std::string name() const override;
	void set_name(const std::string &name) override;
	unsigned int index() const override;
	backend::ChannelType type() const override;
	bool enabled() const override;
	void set_enabled(bool value) override;

private:
	std::string name_;
	unsigned int index_;
	backend::ChannelType type_;
	bool enabled_;
};

class FakeBackend;

class FakeDevice : public backend::Device
{
public:
	FakeDevice(FakeBackend *backend, const std::string &model,
		unsigned int logic_channels, unsigned int analog_channels);

	backend::Backend* backend() const override;
	backend::DeviceKind kind() const override;

	std::string full_name() const override;
	std::string display_name(const DeviceManager &device_manager) const override;

	std::string driver_name() const override;
	std::map<std::string, std::string> info() const override;

	std::string file_name() const override;
	void save_meta_to_settings(QSettings &settings) override;

	void open() override;
	void close() override;
	void start() override;
	void run() override;
	void stop() override;

	bool is_valid() const override;

	std::vector<std::shared_ptr<backend::Channel>> channels() const override;
	std::vector<std::shared_ptr<backend::ChannelGroup>> channel_groups() const override;
	std::vector<std::shared_ptr<backend::ConfigItem>> config_items() const override;

	std::set<backend::Capability> capabilities() const override;

	std::vector<backend::TriggerMatch> trigger_matches() const override;
	backend::TriggerSpec trigger() const override;
	void set_trigger(const backend::TriggerSpec &spec) override;

	void set_data_sink(backend::DataSink *sink) override;

	bool set_continuous(bool enable) override;

	std::vector<backend::DeviceAction> actions() const override;
	void run_action(const std::string &id) override;

	std::vector<backend::DeviceMode> modes() const override;
	int mode() const override;
	void set_mode(int id) override;

	std::vector<backend::DeviceAction> action_list;
	std::vector<std::string> actions_run;

	bool is_open;
	/// Thrown by open() when not empty.
	QString open_error;
	bool continuous;
	bool supports_continuous;
	int run_count;
	std::vector<bool> triggered_runs;
	int start_count;
	std::atomic<int> stop_count;
	/// stop() ends the data at once, on the calling thread, as libsigrok's
	/// demo device does when stopped from its own data feed.
	bool end_on_stop;
	/// Called by stop() with end_on_stop, just before it ends the data.
	std::function<void ()> before_end;
	std::function<void (backend::DataSink&)> script;

private:
	FakeBackend *backend_;
	std::string model_;
	std::vector<std::shared_ptr<backend::Channel>> channels_;
	std::vector<std::shared_ptr<backend::ConfigItem>> config_items_;
	backend::TriggerSpec trigger_;
	backend::DataSink *sink_;
};

class FakeBackend : public backend::Backend
{
public:
	std::string name() const override;

	std::vector<backend::DriverInfo> drivers() const override;
	std::vector<std::pair<std::string, std::string>> serial_ports(
		const std::string &driver) const override;
	std::list<std::shared_ptr<backend::Device>> scan(const std::string &driver,
		const std::vector<std::string> &options) override;
	std::vector<std::string> superseded_drivers() const override;
	void set_device_list_changed_callback(
		std::function<void ()> callback) override;

	bool handles_file(const std::string &file_name) const override;
	std::vector<std::pair<QString, QString>>
		session_file_filters() const override;

	std::vector<std::shared_ptr<backend::FileFormat>> input_formats() const override;
	std::vector<std::shared_ptr<backend::FileFormat>> output_formats() const override;
	std::shared_ptr<backend::FileFormat> input_format_match(
		const std::string &file_name) const override;

	std::shared_ptr<backend::Device> create_session_file(
		const std::string &file_name) override;
	std::shared_ptr<backend::Device> create_input_file(
		const std::string &file_name,
		const std::shared_ptr<backend::FileFormat> &format,
		const std::map<std::string, Glib::VariantBase> &options) override;
	std::shared_ptr<backend::Device> restore_input_file(
		QSettings &settings) override;

	std::shared_ptr<backend::FileWriter> create_writer(
		const std::shared_ptr<backend::FileFormat> &format,
		const std::string &file_name,
		const std::shared_ptr<backend::Device> &device,
		const std::map<std::string, Glib::VariantBase> &options,
		uint64_t samplerate, const Glib::DateTime &start_time) override;

	int log_level() const override;
	void set_log_level(int level) override;
	void set_log_callback(backend::LogCallback callback) override;

	std::vector<std::pair<QString, QString>> version_info() const override;
	std::vector<QString> firmware_paths() const override;
	std::vector<std::pair<QString, QString>> driver_list() const override;

	std::vector<std::string> last_scan_options;
	/// Logged as a warning on each scan when not empty.
	QString scan_warning;
	/// Logged as an error when a device fails to open, when not empty.
	QString open_log;
	backend::LogCallback log_callback;
	std::vector<std::string> scanned_drivers;
	std::vector<std::string> driver_names = {"fake"};
	std::vector<std::string> superseded;
	std::string handled_extension;
	std::function<void ()> device_list_changed;
};

} // namespace test
} // namespace pv

#endif // RISETIME_TEST_BACKEND_FAKEBACKEND_HPP
