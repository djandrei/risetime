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

#ifndef RISETIME_PV_BACKEND_DSL_INTERNAL_HPP
#define RISETIME_PV_BACKEND_DSL_INTERNAL_HPP

#include <condition_variable>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <libsigrok4DSL/libsigrok.h>
#include <libsigrok4DSL/version.h>

#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>

#include "convert.hpp"
#include "dslbackend.hpp"

namespace pv {
namespace backend {
namespace dsl {

class DslBackend;
class DslDevice;

class DslConfigItem : public ConfigItem
{
public:
	DslConfigItem(const DslDevice *device, ConfigId id, int key,
		const std::string &identifier, bool can_set, int channel_index = -1);

	ConfigId id() const override;
	std::string identifier() const override;
	std::string description() const override;

	bool can_get() const override;
	bool can_set() const override;
	bool can_list() const override;

	Glib::VariantBase get() const override;
	void set(const Glib::VariantBase &value) override;
	Glib::VariantContainerBase list() const override;

	std::vector<std::pair<Glib::VariantBase, std::string>>
		named_values() const override;

private:
	const DslDevice *device_;
	ConfigId id_;
	int key_;
	std::string identifier_;
	std::string description_;
	int datatype_;
	bool can_set_;
	int channel_index_;

	const struct sr_channel* channel() const;
};

class DslChannelGroup : public ChannelGroup
{
public:
	DslChannelGroup(const std::shared_ptr<Channel> &channel,
		const std::vector<std::shared_ptr<ConfigItem>> &items);

	std::string name() const override;
	std::vector<std::shared_ptr<Channel>> channels() const override;
	std::vector<std::shared_ptr<ConfigItem>> config_items() const override;

private:
	std::shared_ptr<Channel> channel_;
	std::vector<std::shared_ptr<ConfigItem>> items_;
};

class DslChannel : public Channel
{
public:
	DslChannel(const DslDevice *device, unsigned int index,
		ChannelType type, const std::string &name, bool enabled);

	std::string name() const override;
	void set_name(const std::string &name) override;
	unsigned int index() const override;
	ChannelType type() const override;
	bool enabled() const override;
	void set_enabled(bool value) override;

private:
	const DslDevice *device_;
	unsigned int index_;
	ChannelType type_;
	std::string name_;
	bool enabled_;
};

class DslTriggerLevelItem : public ConfigItem
{
public:
	DslTriggerLevelItem(const DslDevice *device, int channel_index, bool can_set);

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
	const DslDevice *device_;
	int channel_index_;
	bool can_set_;
};

class DslDevice : public Device
{
public:
	DslDevice(DslBackend *backend, ds_device_handle handle,
		const std::string &name);
	DslDevice(DslBackend *backend, const std::string &file_name);
	~DslDevice();

	ds_device_handle handle() const;
	bool is_active() const;

	Backend* backend() const override;
	DeviceKind kind() const override;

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

	std::vector<std::shared_ptr<Channel>> channels() const override;
	std::vector<std::shared_ptr<ChannelGroup>> channel_groups() const override;
	std::vector<std::shared_ptr<ConfigItem>> config_items() const override;

	std::set<Capability> capabilities() const override;

	std::vector<TriggerMatch> trigger_matches() const override;
	TriggerSpec trigger() const override;
	void set_trigger(const TriggerSpec &spec) override;

	void set_data_sink(DataSink *sink) override;

	bool set_continuous(bool enable) override;

	std::vector<DeviceAction> actions() const override;
	void run_action(const std::string &id) override;

	bool scope_mode() const;
	bool channel_scale(int channel_index, AnalogScale &scale,
		const struct sr_channel **channel) const;

	std::vector<DeviceMode> modes() const override;
	int mode() const override;
	void set_mode(int id) override;

	void on_packet(const struct sr_datafeed_packet *packet);
	void on_collect_end(bool error);

private:
	void load_channels();
	void load_config_items();
	void apply_trigger();
	void emit_logic(const std::vector<uint8_t> &data);
	void emit_analog(GSList *probes, const uint8_t *raw, uint64_t num_samples,
		bool scope_frame);
	void request_stop();

private:
	DslBackend *backend_;
	ds_device_handle handle_;
	std::string name_;
	std::string file_name_;
	bool is_file_;
	bool active_;
	std::string driver_name_;

	std::vector<std::shared_ptr<Channel>> channels_;
	std::vector<std::shared_ptr<ConfigItem>> config_items_;
	std::vector<std::shared_ptr<ChannelGroup>> channel_groups_;
	TriggerSpec trigger_;

	std::mutex sink_mutex_;
	DataSink *sink_;

	std::unique_ptr<CrossLogicConverter> converter_;
	std::vector<uint8_t> logic_buffer_;
	std::vector<float> analog_buffer_;
	unsigned int ref_min_, ref_max_;
	uint64_t frames_emitted_;
	bool stop_wanted_;
	bool end_sent_;
	uint64_t emitted_samples_;
	uint64_t sample_limit_;
	bool trigger_pending_;
	bool continuous_;
	uint64_t trigger_position_;

	std::mutex collect_mutex_;
	std::condition_variable collect_cond_;
	bool collecting_;
	bool collect_error_;
};

class DslBackend : public Backend
{
public:
	explicit DslBackend(const Options &options);
	~DslBackend();

	void acquire(DslDevice *device);
	void release(DslDevice *device);
	DslDevice* active_device() const;

	void on_event(int event);
	void on_packet(const struct sr_datafeed_packet *packet);
	void on_log(const char *data, int length);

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
	Options options_;
	int log_level_;
	xlog_context *log_context_;

	mutable std::mutex mutex_;
	DslDevice *active_device_;
	std::map<ds_device_handle, std::weak_ptr<DslDevice>> devices_;
	std::function<void ()> device_list_changed_;
	LogCallback log_callback_;
};

} // namespace dsl
} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_DSL_INTERNAL_HPP
