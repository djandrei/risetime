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

#include <cmath>
#include <algorithm>
#include <cassert>

#include <boost/filesystem.hpp>

#include <QApplication>
#include <QDebug>
#include <QString>

using std::lock_guard;
using std::make_shared;
using std::map;
using std::mutex;
using std::pair;
using std::set;
using std::shared_ptr;
using std::string;
using std::unique_lock;
using std::vector;

namespace pv {
namespace backend {
namespace dsl {

DslConfigItem::DslConfigItem(const DslDevice *device, ConfigId id, int key,
	const string &identifier, bool can_set, int channel_index) :
	device_(device),
	id_(id),
	key_(key),
	identifier_(identifier),
	datatype_(0),
	can_set_(can_set),
	channel_index_(channel_index)
{
	const struct sr_config_info *const info =
		ds_get_actived_device_config_info(key_);
	if (info) {
		description_ = info->name ? info->name : identifier_;
		datatype_ = info->datatype;
	} else {
		description_ = identifier_;
	}
}

const struct sr_channel* DslConfigItem::channel() const
{
	if (channel_index_ < 0)
		return nullptr;

	for (GSList *l = ds_get_actived_device_channels(); l; l = l->next) {
		const struct sr_channel *const ch = (const struct sr_channel*)l->data;
		if (ch->index == channel_index_)
			return ch;
	}

	return nullptr;
}

static void read_reference_range(unsigned int &ref_min, unsigned int &ref_max)
{
	ref_min = 1;
	ref_max = 255;

	GVariant *data = nullptr;
	if ((ds_get_actived_device_config(nullptr, nullptr, SR_CONF_REF_MIN,
		&data) == SR_OK) && data) {
		ref_min = g_variant_get_uint32(data);
		g_variant_unref(data);
	}
	data = nullptr;
	if ((ds_get_actived_device_config(nullptr, nullptr, SR_CONF_REF_MAX,
		&data) == SR_OK) && data) {
		ref_max = g_variant_get_uint32(data);
		g_variant_unref(data);
	}
}

static bool readable_flag(int key)
{
	GVariant *data = nullptr;
	if ((ds_get_actived_device_config(nullptr, nullptr, key, &data) != SR_OK) ||
		!data)
		return false;

	g_variant_unref(data);
	return true;
}

DslTriggerLevelItem::DslTriggerLevelItem(const DslDevice *device,
	int channel_index, bool can_set) :
	device_(device),
	channel_index_(channel_index),
	can_set_(can_set)
{
}

ConfigId DslTriggerLevelItem::id() const
{
	return ConfigId::BackendSpecific;
}

string DslTriggerLevelItem::identifier() const
{
	return "trigger_level";
}

string DslTriggerLevelItem::description() const
{
	return "Trigger level (V)";
}

bool DslTriggerLevelItem::can_get() const
{
	return true;
}

bool DslTriggerLevelItem::can_set() const
{
	return can_set_;
}

bool DslTriggerLevelItem::can_list() const
{
	return false;
}

Glib::VariantBase DslTriggerLevelItem::get() const
{
	AnalogScale scale;
	const struct sr_channel *channel = nullptr;
	if (!device_->channel_scale(channel_index_, scale, &channel))
		throw Error("The device is not open");

	GVariant *data = nullptr;
	if (ds_get_actived_device_config(channel, nullptr, SR_CONF_TRIGGER_VALUE,
		&data) != SR_OK || !data)
		throw Error("Reading the trigger level failed");
	const unsigned int raw = g_variant_get_byte(data);
	g_variant_unref(data);

	return Glib::Variant<double>::create(scale.zero_value +
		(scale.zero_count - raw) * scale.units_per_count);
}

void DslTriggerLevelItem::set(const Glib::VariantBase &value)
{
	if (!can_set_)
		throw Error("The trigger level cannot be changed");
	if (!value.is_of_type(Glib::VariantType("d")))
		throw Error("The trigger level must be a number of volts");

	AnalogScale scale;
	const struct sr_channel *channel = nullptr;
	if (!device_->channel_scale(channel_index_, scale, &channel) ||
		(scale.units_per_count == 0))
		throw Error("The device is not open");

	const double volts =
		Glib::VariantBase::cast_dynamic<Glib::Variant<double>>(value).get();
	const double raw = scale.zero_count -
		(volts - scale.zero_value) / scale.units_per_count;
	const guint8 clamped = (guint8)std::min(std::max(std::lround(raw), 0L), 255L);

	if (ds_set_actived_device_config(channel, nullptr, SR_CONF_TRIGGER_VALUE,
		g_variant_new_byte(clamped)) != SR_OK)
		throw Error("Setting the trigger level failed");
}

Glib::VariantContainerBase DslTriggerLevelItem::list() const
{
	throw Error("The trigger level has no value list");
}

ConfigId DslConfigItem::id() const
{
	return id_;
}

string DslConfigItem::identifier() const
{
	return identifier_;
}

string DslConfigItem::description() const
{
	return description_;
}

bool DslConfigItem::can_get() const
{
	return true;
}

bool DslConfigItem::can_set() const
{
	return can_set_;
}

bool DslConfigItem::can_list() const
{
	if ((id_ != ConfigId::Samplerate) || !device_->is_active())
		return false;

	GVariant *data = nullptr;
	if (ds_get_actived_device_config_list(nullptr, key_, &data) != SR_OK || !data)
		return false;

	g_variant_unref(data);
	return true;
}

Glib::VariantBase DslConfigItem::get() const
{
	if (!device_->is_active())
		throw Error("The device is not open");

	GVariant *data = nullptr;
	if (ds_get_actived_device_config(channel(), nullptr, key_, &data) != SR_OK || !data)
		throw Error("Reading option '" + description_ + "' failed");

	return Glib::VariantBase(data, false);
}

void DslConfigItem::set(const Glib::VariantBase &value)
{
	if (!device_->is_active())
		throw Error("The device is not open");

	if (!can_set_)
		throw Error("Option '" + description_ + "' cannot be changed");

	if (ds_set_actived_device_config(channel(), nullptr, key_,
		const_cast<GVariant*>(value.gobj())) != SR_OK)
		throw Error("Setting option '" + description_ + "' failed");
}

Glib::VariantContainerBase DslConfigItem::list() const
{
	if (!device_->is_active())
		throw Error("The device is not open");

	if (id_ != ConfigId::Samplerate)
		throw Error("Option '" + description_ + "' has no value list");

	GVariant *data = nullptr;
	if (ds_get_actived_device_config_list(nullptr, key_, &data) != SR_OK || !data)
		throw Error("Listing option '" + description_ + "' failed");

	return Glib::VariantContainerBase(data, false);
}

vector<pair<Glib::VariantBase, string>> DslConfigItem::named_values() const
{
	vector<pair<Glib::VariantBase, string>> result;

	if (!device_->is_active())
		return result;

	if (key_ == SR_CONF_PROBE_COUPLING) {
		result.emplace_back(Glib::Variant<guint8>::create(SR_DC_COUPLING), "DC");
		result.emplace_back(Glib::Variant<guint8>::create(SR_AC_COUPLING), "AC");
		return result;
	}

	if (key_ == SR_CONF_TRIGGER_SLOPE) {
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_RISING),
			"Rising");
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_FALLING),
			"Falling");
		return result;
	}

	if (key_ == SR_CONF_TRIGGER_SOURCE) {
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_AUTO), "Auto");
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_CH0),
			"Channel 0");
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_CH1),
			"Channel 1");
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_CH0A1),
			"Channel 0 and 1");
		result.emplace_back(Glib::Variant<guint8>::create(DSO_TRIGGER_CH0O1),
			"Channel 0 or 1");
		return result;
	}

	if (key_ == SR_CONF_PROBE_FACTOR) {
		for (const guint64 factor : {1, 10, 100})
			result.emplace_back(Glib::Variant<guint64>::create(factor),
				"x" + std::to_string(factor));
		return result;
	}

	if (key_ == SR_CONF_PROBE_VDIV) {
		GVariant *dict = nullptr;
		if (ds_get_actived_device_config_list(nullptr, key_, &dict) != SR_OK || !dict)
			return result;

		GVariant *const list =
			g_variant_lookup_value(dict, "vdivs", G_VARIANT_TYPE("at"));
		if (list) {
			gsize count = 0;
			const guint64 *const values = (const guint64*)
				g_variant_get_fixed_array(list, &count, sizeof(guint64));
			for (gsize i = 0; i < count; i++)
				result.emplace_back(Glib::Variant<guint64>::create(values[i]),
					(values[i] >= 1000) ?
						(std::to_string(values[i] / 1000) + " V/div") :
						(std::to_string(values[i]) + " mV/div"));
			g_variant_unref(list);
		}
		g_variant_unref(dict);
		return result;
	}

	if (datatype_ != SR_T_LIST)
		return result;

	GVariant *data = nullptr;
	if (ds_get_actived_device_config_list(nullptr, key_, &data) != SR_OK || !data)
		return result;

	const struct sr_list_item *item =
		(const struct sr_list_item*)g_variant_get_uint64(data);
	g_variant_unref(data);

	for (; item && item->id >= 0; item++)
		result.emplace_back(Glib::Variant<gint16>::create(item->id),
			item->name ? item->name : "");

	return result;
}

DslChannelGroup::DslChannelGroup(const shared_ptr<Channel> &channel,
	const vector<shared_ptr<ConfigItem>> &items) :
	channel_(channel),
	items_(items)
{
}

string DslChannelGroup::name() const
{
	return channel_->name();
}

vector<shared_ptr<Channel>> DslChannelGroup::channels() const
{
	return {channel_};
}

vector<shared_ptr<ConfigItem>> DslChannelGroup::config_items() const
{
	return items_;
}

DslChannel::DslChannel(const DslDevice *device, unsigned int index,
	ChannelType type, const string &name, bool enabled) :
	device_(device),
	index_(index),
	type_(type),
	name_(name),
	enabled_(enabled)
{
}

string DslChannel::name() const
{
	return name_;
}

void DslChannel::set_name(const string &name)
{
	name_ = name;

	if (device_->is_active())
		ds_set_device_channel_name(index_, name.c_str());
}

unsigned int DslChannel::index() const
{
	return index_;
}

ChannelType DslChannel::type() const
{
	return type_;
}

bool DslChannel::enabled() const
{
	return enabled_;
}

void DslChannel::set_enabled(bool value)
{
	if (device_->is_active() &&
		(ds_enable_device_channel_index(index_, value) != SR_OK))
		return;

	enabled_ = value;
}

DslDevice::DslDevice(DslBackend *backend, ds_device_handle handle,
	const string &name) :
	backend_(backend),
	handle_(handle),
	name_(name),
	is_file_(false),
	active_(false),
	sink_(nullptr),
	emitted_samples_(0),
	sample_limit_(0),
	trigger_pending_(false),
	continuous_(false),
	ref_min_(1),
	ref_max_(255),
	frames_emitted_(0),
	stop_wanted_(false),
	end_sent_(false),
	trigger_position_(0),
	collecting_(false),
	collect_error_(false)
{
}

DslDevice::DslDevice(DslBackend *backend, const string &file_name) :
	backend_(backend),
	handle_(NULL_HANDLE),
	name_(boost::filesystem::path(file_name).filename().string()),
	file_name_(file_name),
	is_file_(true),
	active_(false),
	sink_(nullptr),
	emitted_samples_(0),
	sample_limit_(0),
	trigger_pending_(false),
	continuous_(false),
	ref_min_(1),
	ref_max_(255),
	frames_emitted_(0),
	stop_wanted_(false),
	end_sent_(false),
	trigger_position_(0),
	collecting_(false),
	collect_error_(false)
{
}

DslDevice::~DslDevice()
{
	close();
}

ds_device_handle DslDevice::handle() const
{
	return handle_;
}

bool DslDevice::is_active() const
{
	return active_;
}

Backend* DslDevice::backend() const
{
	return backend_;
}

DeviceKind DslDevice::kind() const
{
	return is_file_ ? DeviceKind::SessionFile : DeviceKind::Hardware;
}

string DslDevice::full_name() const
{
	return is_file_ ? file_name_ : ("DreamSourceLab " + name_);
}

string DslDevice::display_name(const DeviceManager&) const
{
	return is_file_ ? name_ : ("DreamSourceLab " + name_);
}

string DslDevice::driver_name() const
{
	return is_file_ ? string() : "dsl";
}

map<string, string> DslDevice::info() const
{
	return {{"vendor", "DreamSourceLab"}, {"model", name_}};
}

string DslDevice::file_name() const
{
	return file_name_;
}

void DslDevice::save_meta_to_settings(QSettings &settings)
{
	(void)settings;
}

void DslDevice::open()
{
	if (active_)
		close();

	backend_->acquire(this);

	if (is_file_) {
		if (ds_device_from_file(file_name_.c_str()) != SR_OK) {
			backend_->release(this);
			throw Error("Failed to open file " + file_name_);
		}

		struct ds_device_base_info *list = nullptr;
		int count = 0;
		if ((ds_get_device_list(&list, &count) != SR_OK) || (count < 1)) {
			backend_->release(this);
			throw Error("Failed to open file " + file_name_);
		}
		handle_ = list[count - 1].handle;
		free(list);
	}

	if (ds_active_device(handle_) != SR_OK) {
		const int error = ds_get_last_error();

		if (is_file_) {
			ds_remove_device(handle_);
			handle_ = NULL_HANDLE;
		}
		backend_->release(this);

		if (error == SR_ERR_DEVICE_FIRMWARE_VERSION_LOW)
			throw Error("The firmware of the device is too old for this "
				"application");
		if (error == SR_ERR_FIRMWARE_NOT_EXIST)
			throw Error("The firmware files for the device were not found");

		throw Error("Failed to open device " + name_);
	}

	active_ = true;

	int init_status = 0;
	if ((ds_get_actived_device_init_status(&init_status) == SR_OK) &&
		(init_status == SR_ST_INCOMPATIBLE)) {
		close();
		throw Error("The FPGA version of the device does not match this "
			"application");
	}

	struct ds_device_full_info device_info;
	if (ds_get_actived_device_info(&device_info) == SR_OK)
		driver_name_ = device_info.driver_name;

	load_channels();
	load_config_items();
}

void DslDevice::close()
{
	if (!active_)
		return;

	if (ds_is_collecting())
		ds_stop_collect();

	ds_release_actived_device();
	active_ = false;

	if (is_file_ && (handle_ != NULL_HANDLE)) {
		ds_remove_device(handle_);
		handle_ = NULL_HANDLE;
	}

	backend_->release(this);
}

void DslDevice::start()
{
	if (!active_)
		throw Error("The device is not open");

	if (!is_file_ && (ds_get_actived_device_mode() == LOGIC))
		apply_trigger();

	vector<unsigned int> enabled_indices;
	unsigned int logic_channels = 0;
	for (const shared_ptr<Channel> &channel : channels_) {
		if (channel->type() != ChannelType::Logic)
			continue;
		logic_channels++;
		if (channel->enabled())
			enabled_indices.push_back(channel->index());
	}

	converter_.reset((logic_channels > 0) ?
		new CrossLogicConverter(enabled_indices, (logic_channels + 7) / 8) :
		nullptr);
	logic_buffer_.clear();
	emitted_samples_ = 0;
	trigger_pending_ = false;
	trigger_position_ = 0;
	sample_limit_ = continuous_ ? 0 : read_config(ConfigId::LimitSamples);
	frames_emitted_ = 0;
	stop_wanted_ = false;
	end_sent_ = false;

	read_reference_range(ref_min_, ref_max_);
}

void DslDevice::run()
{
	if (!active_)
		throw Error("The device is not open");

	{
		lock_guard<mutex> lock(collect_mutex_);
		collecting_ = true;
		collect_error_ = false;
	}

	if (ds_start_collect() != SR_OK) {
		lock_guard<mutex> lock(collect_mutex_);
		collecting_ = false;
		throw Error("Failed to start the capture");
	}

	unique_lock<mutex> lock(collect_mutex_);
	while (collecting_) {
		collect_cond_.wait(lock,
			[this]() { return !collecting_ || stop_wanted_; });

		if (collecting_ && stop_wanted_) {
			stop_wanted_ = false;
			lock.unlock();
			ds_stop_collect();
			lock.lock();
		}
	}

	if (collect_error_)
		throw Error("The capture ended with a device error");
}

void DslDevice::stop()
{
	if (active_)
		ds_stop_collect();
}

bool DslDevice::is_valid() const
{
	return active_;
}

vector<shared_ptr<Channel>> DslDevice::channels() const
{
	return channels_;
}

vector<shared_ptr<ChannelGroup>> DslDevice::channel_groups() const
{
	return channel_groups_;
}

vector<shared_ptr<ConfigItem>> DslDevice::config_items() const
{
	return config_items_;
}

set<Capability> DslDevice::capabilities() const
{
	set<Capability> result;

	if (!active_ || is_file_)
		return result;

	if (modes().size() > 1)
		result.insert(Capability::MultiMode);

	if (scope_mode()) {
		result.insert(Capability::AnalogTrigger);
		result.insert(Capability::ContinuousCapture);
		if (readable_flag(SR_CONF_ZERO))
			result.insert(Capability::Calibration);
	}

	if (driver_name_ != "DSLogic")
		return result;

	if (channels_.size() == 16) {
		result.insert(Capability::StageTrigger);
		result.insert(Capability::SerialTrigger);
	}

	GVariant *data = nullptr;
	if ((ds_get_actived_device_config(nullptr, nullptr, SR_CONF_OPERATION_MODE,
		&data) == SR_OK) && data) {
		result.insert(Capability::StreamMode);
		if (g_variant_get_int16(data) == LO_OP_STREAM)
			result.insert(Capability::ContinuousCapture);
		g_variant_unref(data);
	}

	return result;
}

vector<TriggerMatch> DslDevice::trigger_matches() const
{
	if (is_file_)
		return vector<TriggerMatch>();

	return {TriggerMatch::Zero, TriggerMatch::One, TriggerMatch::Rising,
		TriggerMatch::Falling, TriggerMatch::Edge};
}

TriggerSpec DslDevice::trigger() const
{
	return trigger_;
}

void DslDevice::set_trigger(const TriggerSpec &spec)
{
	if (spec.kind == TriggerKind::Simple) {
		translate_simple_trigger(spec, channels_.size());
	} else {
		const set<Capability> caps = capabilities();
		if (!caps.count((spec.kind == TriggerKind::Staged) ?
			Capability::StageTrigger : Capability::SerialTrigger))
			throw Error("The device does not support this trigger type");

		translate_advanced_trigger(spec, channels_.size());
	}

	trigger_ = spec;
}

void DslDevice::set_data_sink(DataSink *sink)
{
	lock_guard<mutex> lock(sink_mutex_);
	sink_ = sink;
}

vector<DeviceMode> DslDevice::modes() const
{
	vector<DeviceMode> result;

	if (!active_ || is_file_)
		return result;

	for (const GSList *l = ds_get_actived_device_mode_list(); l; l = l->next) {
		const struct sr_dev_mode *const m = (const struct sr_dev_mode*)l->data;
		result.push_back({m->mode, m->name ? m->name : ""});
	}

	return result;
}

int DslDevice::mode() const
{
	return active_ ? ds_get_actived_device_mode() : 0;
}

void DslDevice::set_mode(int id)
{
	if (!active_ || is_file_)
		throw Error("The device mode cannot be changed");

	if (ds_set_actived_device_config(nullptr, nullptr, SR_CONF_DEVICE_MODE,
		g_variant_new_int16(id)) != SR_OK)
		throw Error("Changing the device mode failed");

	trigger_ = TriggerSpec();
	load_channels();
	load_config_items();
}

void DslDevice::request_stop()
{
	{
		lock_guard<mutex> lock(collect_mutex_);
		stop_wanted_ = true;
	}
	collect_cond_.notify_all();
}

void DslDevice::emit_analog(GSList *probes, const uint8_t *raw,
	uint64_t num_samples, bool scope_frame)
{
	vector<shared_ptr<Channel>> packet_channels;
	vector<AnalogScale> scales;

	for (GSList *l = probes; l; l = l->next) {
		const struct sr_channel *const ch = (const struct sr_channel*)l->data;

		shared_ptr<Channel> channel;
		for (const shared_ptr<Channel> &candidate : channels_)
			if (candidate->index() == ch->index)
				channel = candidate;
		if (!channel)
			return;

		packet_channels.push_back(channel);
		scales.push_back((ch->type == SR_CHANNEL_DSO) ?
			scope_scale(ch->hw_offset, ch->vdiv, ch->vfactor, ref_min_, ref_max_) :
			acquisition_scale(ch->hw_offset, ch->bits, ch->map_min, ch->map_max));
	}

	if (packet_channels.empty() || (num_samples == 0))
		return;

	if (scope_frame) {
		if ((frames_emitted_ > 0) && !continuous_)
			return;

		convert_analog_samples(raw, num_samples, scales, analog_buffer_);

		sink_->feed_frame_begin();
		sink_->feed_analog(packet_channels, analog_buffer_.data(), num_samples);
		sink_->feed_frame_end();

		frames_emitted_++;
		if (!is_file_ && !continuous_)
			request_stop();
		return;
	}

	if (sample_limit_ && (emitted_samples_ >= sample_limit_))
		return;
	if (sample_limit_ && (emitted_samples_ + num_samples > sample_limit_))
		num_samples = sample_limit_ - emitted_samples_;

	convert_analog_samples(raw, num_samples, scales, analog_buffer_);
	sink_->feed_analog(packet_channels, analog_buffer_.data(), num_samples);
	emitted_samples_ += num_samples;

	if (sample_limit_ && (emitted_samples_ >= sample_limit_) && !is_file_)
		request_stop();
}

bool DslDevice::set_continuous(bool enable)
{
	if (!active_ || is_file_)
		return !enable;

	if (enable && !capabilities().count(Capability::ContinuousCapture))
		return false;

	if (scope_mode()) {
		continuous_ = enable;
		return true;
	}

	if (ds_set_actived_device_config(nullptr, nullptr, SR_CONF_LOOP_MODE,
		g_variant_new_boolean(enable)) != SR_OK)
		return !enable;

	continuous_ = enable;
	return true;
}

bool DslDevice::scope_mode() const
{
	if (!active_)
		return false;

	for (GSList *l = ds_get_actived_device_channels(); l; l = l->next)
		if (((const struct sr_channel*)l->data)->type == SR_CHANNEL_DSO)
			return true;

	return false;
}

bool DslDevice::channel_scale(int channel_index, AnalogScale &scale,
	const struct sr_channel **channel) const
{
	if (!active_)
		return false;

	unsigned int ref_min = 1, ref_max = 255;
	read_reference_range(ref_min, ref_max);

	for (GSList *l = ds_get_actived_device_channels(); l; l = l->next) {
		const struct sr_channel *const ch = (const struct sr_channel*)l->data;
		if (ch->index != channel_index)
			continue;

		scale = scope_scale(ch->hw_offset, ch->vdiv, ch->vfactor, ref_min, ref_max);
		*channel = ch;
		return true;
	}

	return false;
}

static const std::pair<const char*, int> CalibrationActions[] = {
	{"calibration_auto", SR_CONF_ZERO},
	{"calibration_save", SR_CONF_ZERO_SET},
	{"calibration_load", SR_CONF_ZERO_LOAD},
	{"calibration_defaults", SR_CONF_ZERO_DEFAULT}
};

vector<DeviceAction> DslDevice::actions() const
{
	vector<DeviceAction> result;

	if (!active_ || is_file_ || !scope_mode() || !readable_flag(SR_CONF_ZERO))
		return result;

	result.push_back({"calibration_auto", "Automatic calibration"});
	result.push_back({"calibration_save", "Save the calibration in the device"});
	result.push_back({"calibration_load", "Reload the saved calibration"});
	result.push_back({"calibration_defaults", "Restore the factory calibration"});

	return result;
}

void DslDevice::run_action(const string &id)
{
	if (!active_ || is_file_)
		throw Error("The device is not open");

	for (const std::pair<const char*, int> &action : CalibrationActions) {
		if (id != action.first)
			continue;

		if (ds_set_actived_device_config(nullptr, nullptr, action.second,
			g_variant_new_boolean(TRUE)) != SR_OK)
			throw Error("The device refused the action " + id);
		return;
	}

	throw Error("The device has no action named " + id);
}

void DslDevice::load_channels()
{
	channels_.clear();
	channel_groups_.clear();

	for (GSList *l = ds_get_actived_device_channels(); l; l = l->next) {
		const struct sr_channel *const ch = (const struct sr_channel*)l->data;

		channels_.push_back(make_shared<DslChannel>(this, ch->index,
			(ch->type == SR_CHANNEL_LOGIC) ?
				ChannelType::Logic : ChannelType::Analog,
			ch->name ? ch->name : "", ch->enabled));

		if (ch->type == SR_CHANNEL_LOGIC)
			continue;

		const pair<int, const char*> channel_options[] = {
			{SR_CONF_PROBE_VDIV, "vdiv"},
			{SR_CONF_PROBE_COUPLING, "coupling"},
			{SR_CONF_PROBE_FACTOR, "probe_factor"},
			{SR_CONF_PROBE_MAP_UNIT, "map_unit"},
			{SR_CONF_PROBE_MAP_MIN, "map_min"},
			{SR_CONF_PROBE_MAP_MAX, "map_max"},
			{SR_CONF_PROBE_VGAIN, "calibration_gain"},
			{SR_CONF_PROBE_PREOFF, "calibration_offset"},
		};

		vector<shared_ptr<ConfigItem>> items;
		for (const pair<int, const char*> &option : channel_options) {
			if ((ch->type == SR_CHANNEL_DSO) &&
				(option.first >= SR_CONF_PROBE_MAP_UNIT) &&
				(option.first <= SR_CONF_PROBE_MAP_MAX))
				continue;
			if ((ch->type == SR_CHANNEL_ANALOG) &&
				(option.first == SR_CONF_PROBE_FACTOR))
				continue;

			GVariant *data = nullptr;
			if (ds_get_actived_device_config(ch, nullptr, option.first,
				&data) != SR_OK || !data)
				continue;
			g_variant_unref(data);

			items.push_back(make_shared<DslConfigItem>(this,
				ConfigId::BackendSpecific, option.first, option.second,
				!is_file_, ch->index));
		}

		if (ch->type == SR_CHANNEL_DSO) {
			GVariant *level = nullptr;
			if ((ds_get_actived_device_config(ch, nullptr, SR_CONF_TRIGGER_VALUE,
				&level) == SR_OK) && level) {
				g_variant_unref(level);
				items.push_back(make_shared<DslTriggerLevelItem>(this, ch->index,
					!is_file_));
			}
		}

		if (!items.empty())
			channel_groups_.push_back(
				make_shared<DslChannelGroup>(channels_.back(), items));
	}
}

void DslDevice::load_config_items()
{
	config_items_.clear();

	const bool can_set = !is_file_;

	const auto readable = [](int key) {
		GVariant *data = nullptr;
		if (ds_get_actived_device_config(nullptr, nullptr, key, &data) != SR_OK ||
			!data)
			return false;
		g_variant_unref(data);
		return true;
	};

	if (readable(SR_CONF_SAMPLERATE))
		config_items_.push_back(make_shared<DslConfigItem>(this,
			ConfigId::Samplerate, SR_CONF_SAMPLERATE, "samplerate", can_set));

	if (readable(SR_CONF_LIMIT_SAMPLES))
		config_items_.push_back(make_shared<DslConfigItem>(this,
			ConfigId::LimitSamples, SR_CONF_LIMIT_SAMPLES, "limit_samples",
			can_set));

	if (is_file_)
		return;

	const pair<int, const char*> options[] = {
		{SR_CONF_OPERATION_MODE, "operation_mode"},
		{SR_CONF_BUFFER_OPTIONS, "buffer_options"},
		{SR_CONF_RLE_SUPPORT, "rle"},
		{SR_CONF_CHANNEL_MODE, "channel_mode"},
		{SR_CONF_THRESHOLD, "threshold"},
		{SR_CONF_VTH, "vth"},
		{SR_CONF_FILTER, "filter"},
		{SR_CONF_CLOCK_TYPE, "clock_type"},
		{SR_CONF_CLOCK_EDGE, "clock_edge"},
		{SR_CONF_HORIZ_TRIGGERPOS, "horiz_triggerpos"},
		{SR_CONF_TIMEBASE, "timebase"},
		{SR_CONF_BANDWIDTH_LIMIT, "bandwidth_limit"},
		{SR_CONF_TRIGGER_SOURCE, "trigger_source"},
		{SR_CONF_TRIGGER_SLOPE, "trigger_slope"},
		{SR_CONF_TRIGGER_HOLDOFF, "trigger_holdoff"},
		{SR_CONF_TRIGGER_MARGIN, "trigger_margin"},
		{SR_CONF_ROLL, "roll"},
	};

	for (const pair<int, const char*> &option : options)
		if (readable(option.first))
			config_items_.push_back(make_shared<DslConfigItem>(this,
				ConfigId::BackendSpecific, option.first, option.second, true));
}

void DslDevice::apply_trigger()
{
	ds_trigger_reset();

	if (trigger_.kind != TriggerKind::Simple) {
		const TriggerProgram program =
			translate_advanced_trigger(trigger_, channels_.size());

		ds_trigger_set_en(1);
		ds_trigger_set_mode(program.mode);
		ds_trigger_set_stage(program.stage_setting);

		for (const TriggerProgram::StageValue &value : program.values) {
			std::string trigger0 = value.trigger0, trigger1 = value.trigger1;
			ds_trigger_stage_set_value(value.stage, value.probes,
				&trigger0[0], &trigger1[0]);
		}
		for (const TriggerProgram::StageLogic &logic : program.logic)
			ds_trigger_stage_set_logic(logic.stage, TriggerProbes, logic.logic);
		for (const TriggerProgram::StageInvert &invert : program.invert)
			ds_trigger_stage_set_inv(invert.stage, TriggerProbes,
				invert.invert0, invert.invert1);
		for (const TriggerProgram::StageCount &count : program.counts)
			ds_trigger_stage_set_count(count.stage, TriggerProbes,
				count.count0, count.count1);
		return;
	}

	const SimpleTriggerSetting setting =
		translate_simple_trigger(trigger_, channels_.size());

	ds_trigger_set_mode(SIMPLE_TRIGGER);

	for (size_t probe = 0; probe < setting.probe_codes.size(); probe++)
		ds_trigger_probe_set(probe, setting.probe_codes[probe], 'X');

	ds_trigger_set_en(setting.enabled ? 1 : 0);
}

void DslDevice::emit_logic(const vector<uint8_t> &data)
{
	const unsigned int unit_size = converter_->unit_size();
	uint64_t samples = data.size() / unit_size;
	const uint8_t *ptr = data.data();

	if (sample_limit_ && (emitted_samples_ + samples > sample_limit_))
		samples = sample_limit_ - emitted_samples_;

	if (trigger_pending_ && (trigger_position_ <= emitted_samples_ + samples)) {
		const uint64_t before = (trigger_position_ > emitted_samples_) ?
			(trigger_position_ - emitted_samples_) : 0;

		if (before > 0) {
			sink_->feed_logic(ptr, before * unit_size, unit_size);
			ptr += before * unit_size;
			samples -= before;
			emitted_samples_ += before;
		}

		sink_->feed_trigger();
		trigger_pending_ = false;
	}

	if (samples > 0) {
		sink_->feed_logic(ptr, samples * unit_size, unit_size);
		emitted_samples_ += samples;
	}
}

void DslDevice::on_packet(const struct sr_datafeed_packet *packet)
{
	lock_guard<mutex> lock(sink_mutex_);

	if (!sink_)
		return;

	switch (packet->type) {
	case SR_DF_HEADER:
		sink_->feed_header();
		break;

	case SR_DF_TRIGGER:
	{
		const struct ds_trigger_pos *const position =
			(const struct ds_trigger_pos*)packet->payload;
		if (position) {
			trigger_pending_ = true;
			trigger_position_ = position->real_pos;
		}
		break;
	}

	case SR_DF_LOGIC:
	{
		const struct sr_datafeed_logic *const logic =
			(const struct sr_datafeed_logic*)packet->payload;
		if (!converter_ || !logic || !logic->data ||
			(logic->format != LA_CROSS_DATA))
			break;

		logic_buffer_.clear();
		converter_->convert((const uint8_t*)logic->data, logic->length,
			logic_buffer_);
		if (!logic_buffer_.empty())
			emit_logic(logic_buffer_);
		break;
	}

	case SR_DF_DSO:
	{
		const struct sr_datafeed_dso *const dso =
			(const struct sr_datafeed_dso*)packet->payload;
		if (dso && dso->data && (dso->num_samples > 0))
			emit_analog(dso->probes, (const uint8_t*)dso->data,
				dso->num_samples, true);
		break;
	}

	case SR_DF_ANALOG:
	{
		const struct sr_datafeed_analog *const analog =
			(const struct sr_datafeed_analog*)packet->payload;
		if (analog && analog->data && (analog->num_samples > 0))
			emit_analog(analog->probes, (const uint8_t*)analog->data,
				analog->num_samples, false);
		break;
	}

	case SR_DF_OVERFLOW:
		qWarning() << QApplication::tr(
			"The DreamSourceLab device reported a data overflow");
		break;

	case SR_DF_END:
		if (end_sent_)
			break;
		end_sent_ = true;

		if (trigger_pending_) {
			sink_->feed_trigger();
			trigger_pending_ = false;
		}
		sink_->feed_end();
		break;

	default:
		break;
	}
}

void DslDevice::on_collect_end(bool error)
{
	{
		lock_guard<mutex> lock(collect_mutex_);
		collecting_ = false;
		collect_error_ = error;
	}

	collect_cond_.notify_all();
}

} // namespace dsl
} // namespace backend
} // namespace pv
