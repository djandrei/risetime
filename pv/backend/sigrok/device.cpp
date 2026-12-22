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

#include <algorithm>
#include <cassert>

#include <boost/algorithm/string/join.hpp>

#include <QString>

#include <pv/devicemanager.hpp>

using std::dynamic_pointer_cast;
using std::make_shared;
using std::map;
using std::set;
using std::shared_ptr;
using std::static_pointer_cast;
using std::string;
using std::vector;

using boost::algorithm::join;

namespace pv {
namespace backend {
namespace sigrok {

SigrokChannel::SigrokChannel(shared_ptr<::sigrok::Channel> channel) :
	channel_(channel)
{
}

shared_ptr<::sigrok::Channel> SigrokChannel::sr_channel() const
{
	return channel_;
}

string SigrokChannel::name() const
{
	return channel_->name();
}

void SigrokChannel::set_name(const string &name)
{
	channel_->set_name(name);
}

unsigned int SigrokChannel::index() const
{
	return channel_->index();
}

ChannelType SigrokChannel::type() const
{
	return (channel_->type() == ::sigrok::ChannelType::LOGIC) ?
		ChannelType::Logic : ChannelType::Analog;
}

bool SigrokChannel::enabled() const
{
	return channel_->enabled();
}

void SigrokChannel::set_enabled(bool value)
{
	channel_->set_enabled(value);
}

SigrokChannelGroup::SigrokChannelGroup(const SigrokDevice *device,
	shared_ptr<::sigrok::ChannelGroup> group) :
	device_(device),
	group_(group)
{
}

string SigrokChannelGroup::name() const
{
	return group_->name();
}

vector<shared_ptr<Channel>> SigrokChannelGroup::channels() const
{
	vector<shared_ptr<Channel>> result;

	for (const shared_ptr<::sigrok::Channel> &channel : group_->channels())
		result.push_back(device_->wrap(channel));

	return result;
}

vector<shared_ptr<ConfigItem>> SigrokChannelGroup::config_items() const
{
	return make_config_items(group_);
}

SigrokDevice::SigrokDevice(SigrokBackend *backend) :
	backend_(backend),
	sink_(nullptr),
	continuous_(false),
	saved_sample_limit_(0)
{
}

SigrokDevice::~SigrokDevice()
{
	if (session_)
		session_->remove_datafeed_callbacks();
}

shared_ptr<::sigrok::Device> SigrokDevice::sr_device() const
{
	return device_;
}

shared_ptr<Channel> SigrokDevice::wrap(
	const shared_ptr<::sigrok::Channel> &channel) const
{
	const auto iter = channel_map_.find(channel.get());
	if (iter != channel_map_.end())
		return iter->second;

	const shared_ptr<Channel> wrapped = make_shared<SigrokChannel>(channel);
	channel_map_[channel.get()] = wrapped;
	return wrapped;
}

Backend* SigrokDevice::backend() const
{
	return backend_;
}

map<string, string> SigrokDevice::info() const
{
	map<string, string> result;

	if (!device_)
		return result;

	if (device_->vendor().length() > 0)
		result["vendor"] = device_->vendor();
	if (device_->model().length() > 0)
		result["model"] = device_->model();
	if (device_->version().length() > 0)
		result["version"] = device_->version();
	if (device_->serial_number().length() > 0)
		result["serial_num"] = device_->serial_number();
	if (device_->connection_id().length() > 0)
		result["connection_id"] = device_->connection_id();

	return result;
}

void SigrokDevice::save_meta_to_settings(QSettings &settings)
{
	(void)settings;
}

void SigrokDevice::start()
{
	assert(session_);

	try {
		session_->start();
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokDevice::run()
{
	assert(device_);
	assert(session_);

	try {
		session_->run();
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokDevice::stop()
{
	assert(session_);

	try {
		session_->stop();
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

bool SigrokDevice::is_valid() const
{
	return (bool)device_;
}

vector<shared_ptr<Channel>> SigrokDevice::channels() const
{
	vector<shared_ptr<Channel>> result;

	if (!device_)
		return result;

	for (const shared_ptr<::sigrok::Channel> &channel : device_->channels())
		result.push_back(wrap(channel));

	return result;
}

vector<shared_ptr<ChannelGroup>> SigrokDevice::channel_groups() const
{
	vector<shared_ptr<ChannelGroup>> result;

	if (!device_)
		return result;

	for (auto &entry : device_->channel_groups()) {
		shared_ptr<ChannelGroup> &group = group_map_[entry.second.get()];
		if (!group)
			group = make_shared<SigrokChannelGroup>(this, entry.second);
		result.push_back(group);
	}

	return result;
}

vector<shared_ptr<ConfigItem>> SigrokDevice::config_items() const
{
	return make_config_items(device_);
}

set<Capability> SigrokDevice::capabilities() const
{
	set<Capability> result;

	if ((kind() == DeviceKind::Hardware) && config_can_set(ConfigId::LimitSamples))
		result.insert(Capability::ContinuousCapture);

	return result;
}

vector<TriggerMatch> SigrokDevice::trigger_matches() const
{
	vector<TriggerMatch> result;

	if (!device_)
		return result;

	try {
		if (!device_->config_check(::sigrok::ConfigKey::TRIGGER_MATCH,
			::sigrok::Capability::LIST))
			return result;

		const Glib::VariantContainerBase gvar =
			device_->config_list(::sigrok::ConfigKey::TRIGGER_MATCH);

		for (unsigned int i = 0; i < gvar.get_n_children(); i++) {
			Glib::VariantBase tmp_vb;
			gvar.get_child(tmp_vb, i);

			Glib::Variant<int32_t> tmp_v =
				Glib::VariantBase::cast_dynamic< Glib::Variant<int32_t> >(tmp_vb);

			result.push_back((TriggerMatch)tmp_v.get());
		}
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}

	return result;
}

TriggerSpec SigrokDevice::trigger() const
{
	TriggerSpec spec;

	if (!session_)
		return spec;

	const shared_ptr<::sigrok::Trigger> trigger = session_->trigger();
	if (!trigger)
		return spec;

	for (auto stage : trigger->stages()) {
		TriggerSpec::Stage spec_stage;
		for (auto match : stage->matches())
			spec_stage.push_back({wrap(match->channel()),
				(TriggerMatch)match->type()->id()});
		spec.stages.push_back(spec_stage);
	}

	return spec;
}

void SigrokDevice::set_trigger(const TriggerSpec &spec)
{
	assert(session_);

	try {
		auto new_trigger = backend_->context()->create_trigger("risetime");

		for (const TriggerSpec::Stage &spec_stage : spec.stages) {
			auto new_stage = new_trigger->add_stage();
			for (const TriggerSpec::Match &match : spec_stage) {
				const shared_ptr<SigrokChannel> channel =
					dynamic_pointer_cast<SigrokChannel>(match.channel);
				assert(channel);
				new_stage->add_match(channel->sr_channel(),
					::sigrok::TriggerMatchType::get((int)match.type));
			}
		}

		session_->set_trigger(
			new_trigger->stages().empty() ? nullptr : new_trigger);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokDevice::set_data_sink(DataSink *sink)
{
	sink_ = sink;
}

static const uint64_t ContinuousSampleLimit = 1000000000000000ULL;

bool SigrokDevice::set_continuous(bool enable)
{
	if (enable == continuous_)
		return true;

	if (!config_can_set(ConfigId::LimitSamples))
		return !enable;

	try {
		if (enable) {
			saved_sample_limit_ = read_config(ConfigId::LimitSamples);
			config_set(ConfigId::LimitSamples,
				Glib::Variant<guint64>::create(ContinuousSampleLimit));
		} else {
			config_set(ConfigId::LimitSamples,
				Glib::Variant<guint64>::create(saved_sample_limit_));
		}
	} catch (Error&) {
		return false;
	}

	continuous_ = enable;
	return true;
}

vector<DeviceMode> SigrokDevice::modes() const
{
	return vector<DeviceMode>();
}

int SigrokDevice::mode() const
{
	return 0;
}

void SigrokDevice::set_mode(int id)
{
	(void)id;
}

void SigrokDevice::attach_session()
{
	assert(session_);

	session_->remove_datafeed_callbacks();
	session_->add_datafeed_callback([=]
		(shared_ptr<::sigrok::Device> device, shared_ptr<::sigrok::Packet> packet) {
			data_feed_in(device, packet);
		});
}

void SigrokDevice::reset_channels()
{
	channel_map_.clear();
	group_map_.clear();
}

void SigrokDevice::data_feed_in(shared_ptr<::sigrok::Device> device,
	shared_ptr<::sigrok::Packet> packet)
{
	(void)device;

	assert(device);
	assert(device == device_);
	assert(packet);

	if (!sink_)
		return;

	switch (packet->type()->id()) {
	case SR_DF_HEADER:
		sink_->feed_header();
		break;

	case SR_DF_META:
	{
		const shared_ptr<::sigrok::Meta> meta =
			dynamic_pointer_cast<::sigrok::Meta>(packet->payload());
		for (auto &entry : meta->config())
			if (entry.first->id() == SR_CONF_SAMPLERATE)
				sink_->feed_samplerate(
					g_variant_get_uint64(entry.second.gobj()));
		break;
	}

	case SR_DF_TRIGGER:
		sink_->feed_trigger();
		break;

	case SR_DF_LOGIC:
	{
		const shared_ptr<::sigrok::Logic> logic =
			dynamic_pointer_cast<::sigrok::Logic>(packet->payload());
		sink_->feed_logic((const uint8_t*)logic->data_pointer(),
			logic->data_length(), logic->unit_size());
		break;
	}

	case SR_DF_ANALOG:
	{
		const shared_ptr<::sigrok::Analog> analog =
			dynamic_pointer_cast<::sigrok::Analog>(packet->payload());

		vector<shared_ptr<Channel>> channels;
		for (const shared_ptr<::sigrok::Channel> &channel : analog->channels())
			channels.push_back(wrap(channel));

		analog_buffer_.resize(analog->num_samples() * channels.size());
		if (!analog_buffer_.empty())
			analog->get_data_as_float(analog_buffer_.data());

		sink_->feed_analog(channels, analog_buffer_.data(),
			analog->num_samples());
		break;
	}

	case SR_DF_FRAME_BEGIN:
		sink_->feed_frame_begin();
		break;

	case SR_DF_FRAME_END:
		sink_->feed_frame_end();
		break;

	case SR_DF_END:
		sink_->feed_end();
		break;

	default:
		break;
	}
}

HardwareDevice::HardwareDevice(SigrokBackend *backend,
	shared_ptr<::sigrok::HardwareDevice> device) :
	SigrokDevice(backend),
	device_open_(false)
{
	device_ = device;
}

HardwareDevice::~HardwareDevice()
{
	close();
}

shared_ptr<::sigrok::HardwareDevice> HardwareDevice::hardware_device() const
{
	return static_pointer_cast<::sigrok::HardwareDevice>(device_);
}

DeviceKind HardwareDevice::kind() const
{
	return DeviceKind::Hardware;
}

string HardwareDevice::full_name() const
{
	vector<string> parts = {};
	if (device_->vendor().length() > 0)
		parts.push_back(device_->vendor());
	if (device_->model().length() > 0)
		parts.push_back(device_->model());
	if (device_->version().length() > 0)
		parts.push_back(device_->version());
	// Some drivers report the model as the serial number (the fx2lafw
	// Saleae Logic clones); it is not repeated.
	const string serial = device_->serial_number();
	if ((serial.length() > 0) && (serial != device_->model()) &&
		(serial != device_->vendor()) &&
		(serial != device_->vendor() + " " + device_->model()))
		parts.push_back("[S/N: " + serial + "]");
	if (device_->connection_id().length() > 0)
		parts.push_back("(" + device_->connection_id() + ")");
	return join(parts, " ");
}

string HardwareDevice::display_name(const DeviceManager &device_manager) const
{
	const map<string, string> own_info = info();

	const auto &devices = device_manager.devices();
	const bool multiple_dev = any_of(devices.begin(), devices.end(),
		[&](shared_ptr<Device> dev) {
			if (dev.get() == this)
				return false;
			const map<string, string> other_info = dev->info();
			const auto value = [](const map<string, string> &m, const char *key) {
				const auto iter = m.find(key);
				return (iter == m.end()) ? string() : iter->second;
			};
			return value(other_info, "vendor") == value(own_info, "vendor") &&
				value(other_info, "model") == value(own_info, "model");
		});

	vector<string> parts = {};
	if (device_->vendor().length() > 0)
		parts.push_back(device_->vendor());
	if (device_->model().length() > 0)
		parts.push_back(device_->model());

	if (multiple_dev) {
		if (device_->version().length() > 0)
			parts.push_back(device_->version());
		if (device_->serial_number().length() > 0)
			parts.push_back("[S/N: " + device_->serial_number() + "]");
		if ((device_->serial_number().length() == 0) &&
			(device_->connection_id().length() > 0))
			parts.push_back("(" + device_->connection_id() + ")");
	}

	return join(parts, " ");
}

string HardwareDevice::driver_name() const
{
	return hardware_device()->driver()->name();
}

string HardwareDevice::file_name() const
{
	return string();
}

void HardwareDevice::open()
{
	if (device_open_)
		close();

	try {
		device_->open();
	} catch (const ::sigrok::Error &e) {
		throw QString(e.what());
	}

	device_open_ = true;

	// The channel wrappers are kept: the libsigrok device and its channels
	// stay the same across opens, and sessions that recorded with this
	// device earlier find their signals by these objects.

	session_ = backend_->context()->create_session();
	session_->add_device(device_);
	attach_session();
}

void HardwareDevice::close()
{
	if (device_open_)
		device_->close();

	if (session_)
		session_->remove_devices();

	device_open_ = false;
}

} // namespace sigrok
} // namespace backend
} // namespace pv
