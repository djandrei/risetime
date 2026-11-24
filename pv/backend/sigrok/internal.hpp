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

#ifndef RISETIME_PV_BACKEND_SIGROK_INTERNAL_HPP
#define RISETIME_PV_BACKEND_SIGROK_INTERNAL_HPP

#include <atomic>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <libsigrokcxx/libsigrokcxx.hpp>

#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>

namespace pv {
namespace backend {
namespace sigrok {

class SigrokBackend;
class SigrokDevice;

class SigrokConfigItem : public ConfigItem
{
public:
	SigrokConfigItem(std::shared_ptr<::sigrok::Configurable> configurable,
		const ::sigrok::ConfigKey *key);

	ConfigId id() const override;
	std::string identifier() const override;
	std::string description() const override;

	bool can_get() const override;
	bool can_set() const override;
	bool can_list() const override;

	Glib::VariantBase get() const override;
	void set(const Glib::VariantBase &value) override;
	Glib::VariantContainerBase list() const override;

private:
	std::shared_ptr<::sigrok::Configurable> configurable_;
	const ::sigrok::ConfigKey *key_;
	bool can_get_, can_set_, can_list_;
};

std::vector<std::shared_ptr<ConfigItem>> make_config_items(
	std::shared_ptr<::sigrok::Configurable> configurable);

class SigrokChannel : public Channel
{
public:
	explicit SigrokChannel(std::shared_ptr<::sigrok::Channel> channel);

	std::shared_ptr<::sigrok::Channel> sr_channel() const;

	std::string name() const override;
	void set_name(const std::string &name) override;
	unsigned int index() const override;
	ChannelType type() const override;
	bool enabled() const override;
	void set_enabled(bool value) override;

private:
	std::shared_ptr<::sigrok::Channel> channel_;
};

class SigrokChannelGroup : public ChannelGroup
{
public:
	SigrokChannelGroup(const SigrokDevice *device,
		std::shared_ptr<::sigrok::ChannelGroup> group);

	std::string name() const override;
	std::vector<std::shared_ptr<Channel>> channels() const override;
	std::vector<std::shared_ptr<ConfigItem>> config_items() const override;

private:
	const SigrokDevice *device_;
	std::shared_ptr<::sigrok::ChannelGroup> group_;
};

class SigrokDevice : public Device
{
protected:
	explicit SigrokDevice(SigrokBackend *backend);

public:
	~SigrokDevice();

	std::shared_ptr<::sigrok::Device> sr_device() const;
	std::shared_ptr<Channel> wrap(
		const std::shared_ptr<::sigrok::Channel> &channel) const;

	Backend* backend() const override;

	std::map<std::string, std::string> info() const override;

	void save_meta_to_settings(QSettings &settings) override;

	void start() override;
	void run() override;
	void stop() override;

	bool is_valid() const override;

	std::vector<std::shared_ptr<Channel>> channels() const override;
	std::vector<std::shared_ptr<ChannelGroup>> channel_groups() const override;
	std::vector<std::shared_ptr<ConfigItem>> config_items() const override;

	std::set<Capability> capabilities() const override;

	std::vector<TriggerMatch> trigger_matches() const override;
	TriggerSpec trigger() const override;
	void set_trigger(const TriggerSpec &spec) override;

	void set_data_sink(DataSink *sink) override;

	bool set_continuous(bool enable) override;

	std::vector<DeviceMode> modes() const override;
	int mode() const override;
	void set_mode(int id) override;

protected:
	void attach_session();
	void reset_channels();

private:
	void data_feed_in(std::shared_ptr<::sigrok::Device> device,
		std::shared_ptr<::sigrok::Packet> packet);

protected:
	SigrokBackend *backend_;
	std::shared_ptr<::sigrok::Session> session_;
	std::shared_ptr<::sigrok::Device> device_;

private:
	DataSink *sink_;
	bool continuous_;
	uint64_t saved_sample_limit_;
	mutable std::map<::sigrok::Channel*, std::shared_ptr<Channel>> channel_map_;
	mutable std::map<::sigrok::ChannelGroup*, std::shared_ptr<ChannelGroup>> group_map_;
	std::vector<float> analog_buffer_;
};

class HardwareDevice final : public SigrokDevice
{
public:
	HardwareDevice(SigrokBackend *backend,
		std::shared_ptr<::sigrok::HardwareDevice> device);
	~HardwareDevice();

	std::shared_ptr<::sigrok::HardwareDevice> hardware_device() const;

	DeviceKind kind() const override;
	std::string full_name() const override;
	std::string display_name(const DeviceManager &device_manager) const override;
	std::string driver_name() const override;
	std::string file_name() const override;

	void open() override;
	void close() override;

private:
	bool device_open_;
};

class File : public SigrokDevice
{
protected:
	File(SigrokBackend *backend, const std::string &file_name);

public:
	std::string full_name() const override;
	std::string display_name(const DeviceManager &device_manager) const override;
	std::string driver_name() const override;
	std::string file_name() const override;

protected:
	std::string file_name_;
};

class SessionFile final : public File
{
public:
	SessionFile(SigrokBackend *backend, const std::string &file_name);

	DeviceKind kind() const override;

	void open() override;
	void close() override;
};

class InputFile final : public File
{
private:
	static const std::streamsize BufferSize;

public:
	InputFile(SigrokBackend *backend, const std::string &file_name,
		std::shared_ptr<::sigrok::InputFormat> format,
		const std::map<std::string, Glib::VariantBase> &options);

	InputFile(SigrokBackend *backend, QSettings &settings);

	DeviceKind kind() const override;

	void save_meta_to_settings(QSettings &settings) override;

	void open() override;
	void close() override;

	void start() override;
	void run() override;
	void stop() override;

private:
	std::shared_ptr<::sigrok::InputFormat> format_;
	std::map<std::string, Glib::VariantBase> options_;
	std::shared_ptr<::sigrok::Input> input_;
	std::ifstream *f;
	std::atomic<bool> interrupt_;
};

class SigrokInputFormat : public FileFormat
{
public:
	explicit SigrokInputFormat(std::shared_ptr<::sigrok::InputFormat> format);

	std::shared_ptr<::sigrok::InputFormat> sr_format() const;

	std::string name() const override;
	std::string description() const override;
	std::vector<std::string> extensions() const override;
	std::vector<FormatOption> options() const override;
	std::map<std::string, Glib::VariantBase> parse_options(
		const std::vector<std::string> &user_spec) const override;

private:
	std::shared_ptr<::sigrok::InputFormat> format_;
};

class SigrokOutputFormat : public FileFormat
{
public:
	explicit SigrokOutputFormat(std::shared_ptr<::sigrok::OutputFormat> format);

	std::shared_ptr<::sigrok::OutputFormat> sr_format() const;

	std::string name() const override;
	std::string description() const override;
	std::vector<std::string> extensions() const override;
	std::vector<FormatOption> options() const override;
	std::map<std::string, Glib::VariantBase> parse_options(
		const std::vector<std::string> &user_spec) const override;

private:
	std::shared_ptr<::sigrok::OutputFormat> format_;
};

class SigrokFileWriter : public FileWriter
{
public:
	SigrokFileWriter(std::shared_ptr<::sigrok::Context> context,
		std::shared_ptr<::sigrok::OutputFormat> format,
		const std::string &file_name,
		std::shared_ptr<::sigrok::Device> device,
		const std::map<std::string, Glib::VariantBase> &options,
		uint64_t samplerate, const Glib::DateTime &start_time);

	void send_logic(const uint8_t *data, size_t data_size,
		unsigned int unit_size) override;
	void send_analog(const std::shared_ptr<Channel> &channel,
		const float *data, size_t num_samples) override;
	void end() override;

private:
	void receive(std::shared_ptr<::sigrok::Packet> packet);

public:
	std::map<Channel*, std::shared_ptr<::sigrok::Channel>> channel_map;

private:
	std::shared_ptr<::sigrok::Context> context_;
	std::shared_ptr<::sigrok::Output> output_;
	std::ofstream output_stream_;
};

class SigrokBackend : public Backend
{
public:
	SigrokBackend();
	~SigrokBackend();

	std::shared_ptr<::sigrok::Context> context() const;

	std::string name() const override;

	std::vector<DriverInfo> drivers() const override;
	std::vector<std::pair<std::string, std::string>> serial_ports(
		const std::string &driver) const override;
	std::list<std::shared_ptr<Device>> scan(const std::string &driver,
		const std::vector<std::string> &options) override;
	std::vector<std::string> superseded_drivers() const override;
	void set_device_list_changed_callback(
		std::function<void ()> callback) override;

	bool handles_file(const std::string &file_name) const override;
	std::vector<std::pair<QString, QString>>
		session_file_filters() const override;

	std::vector<std::shared_ptr<FileFormat>> input_formats() const override;
	std::vector<std::shared_ptr<FileFormat>> output_formats() const override;
	std::shared_ptr<FileFormat> input_format_match(
		const std::string &file_name) const override;

	std::shared_ptr<Device> create_session_file(
		const std::string &file_name) override;
	std::shared_ptr<Device> create_input_file(const std::string &file_name,
		const std::shared_ptr<FileFormat> &format,
		const std::map<std::string, Glib::VariantBase> &options) override;
	std::shared_ptr<Device> restore_input_file(QSettings &settings) override;

	std::shared_ptr<FileWriter> create_writer(
		const std::shared_ptr<FileFormat> &format,
		const std::string &file_name,
		const std::shared_ptr<Device> &device,
		const std::map<std::string, Glib::VariantBase> &options,
		uint64_t samplerate, const Glib::DateTime &start_time) override;

	int log_level() const override;
	void set_log_level(int level) override;
	void set_log_callback(LogCallback callback) override;

	std::vector<std::pair<QString, QString>> version_info() const override;
	std::vector<QString> firmware_paths() const override;
	std::vector<std::pair<QString, QString>> driver_list() const override;

private:
	static bool driver_supported(std::shared_ptr<::sigrok::Driver> driver);

private:
	std::shared_ptr<::sigrok::Context> context_;
	mutable std::vector<std::shared_ptr<FileFormat>> input_formats_;
	mutable std::vector<std::shared_ptr<FileFormat>> output_formats_;
};

} // namespace sigrok
} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_SIGROK_INTERNAL_HPP
