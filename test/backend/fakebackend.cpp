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

#include "fakebackend.hpp"

using std::list;
using std::make_shared;
using std::map;
using std::pair;
using std::set;
using std::shared_ptr;
using std::string;
using std::vector;

using namespace pv::backend;

namespace pv {
namespace test {

FakeConfigItem::FakeConfigItem(ConfigId id, const string &identifier,
	const Glib::VariantBase &value, const vector<uint64_t> &list_values) :
	id_(id),
	identifier_(identifier),
	value_(value),
	list_values_(list_values)
{
}

ConfigId FakeConfigItem::id() const
{
	return id_;
}

string FakeConfigItem::identifier() const
{
	return identifier_;
}

string FakeConfigItem::description() const
{
	return identifier_;
}

bool FakeConfigItem::can_get() const
{
	return true;
}

bool FakeConfigItem::can_set() const
{
	return true;
}

bool FakeConfigItem::can_list() const
{
	return !list_values_.empty();
}

Glib::VariantBase FakeConfigItem::get() const
{
	return value_;
}

void FakeConfigItem::set(const Glib::VariantBase &value)
{
	if (!value.is_of_type(value_.get_type()))
		throw Error("Wrong value type");

	value_ = value;
}

Glib::VariantContainerBase FakeConfigItem::list() const
{
	if (list_values_.empty())
		throw Error("No list available");

	return Glib::Variant< vector<guint64> >::create(
		vector<guint64>(list_values_.begin(), list_values_.end()));
}

FakeChannel::FakeChannel(const string &name, unsigned int index,
	ChannelType type) :
	name_(name),
	index_(index),
	type_(type),
	enabled_(true)
{
}

string FakeChannel::name() const
{
	return name_;
}

void FakeChannel::set_name(const string &name)
{
	name_ = name;
}

unsigned int FakeChannel::index() const
{
	return index_;
}

ChannelType FakeChannel::type() const
{
	return type_;
}

bool FakeChannel::enabled() const
{
	return enabled_;
}

void FakeChannel::set_enabled(bool value)
{
	enabled_ = value;
}

FakeDevice::FakeDevice(FakeBackend *backend, const string &model,
	unsigned int logic_channels, unsigned int analog_channels) :
	is_open(false),
	continuous(false),
	supports_continuous(true),
	stop_count(0),
	end_on_stop(false),
	run_count(0),
	start_count(0),
	backend_(backend),
	model_(model),
	sink_(nullptr)
{
	for (unsigned int i = 0; i < logic_channels; i++)
		channels_.push_back(make_shared<FakeChannel>(
			"D" + std::to_string(i), i, ChannelType::Logic));

	for (unsigned int i = 0; i < analog_channels; i++)
		channels_.push_back(make_shared<FakeChannel>(
			"A" + std::to_string(i), logic_channels + i, ChannelType::Analog));

	config_items_.push_back(make_shared<FakeConfigItem>(ConfigId::Samplerate,
		"samplerate", Glib::Variant<guint64>::create(1000000),
		vector<uint64_t>{1000000, 2000000, 4000000}));
	config_items_.push_back(make_shared<FakeConfigItem>(ConfigId::LimitSamples,
		"limit_samples", Glib::Variant<guint64>::create(1000)));
}

Backend* FakeDevice::backend() const
{
	return backend_;
}

DeviceKind FakeDevice::kind() const
{
	return DeviceKind::Hardware;
}

string FakeDevice::full_name() const
{
	return "Fake " + model_;
}

string FakeDevice::display_name(const DeviceManager&) const
{
	return "Fake " + model_;
}

string FakeDevice::driver_name() const
{
	return "fake";
}

map<string, string> FakeDevice::info() const
{
	return {{"vendor", "Fake"}, {"model", model_}};
}

string FakeDevice::file_name() const
{
	return string();
}

void FakeDevice::save_meta_to_settings(QSettings&)
{
}

void FakeDevice::open()
{
	// Like HardwareDevice::open(), which reports libsigrok errors as QString.
	if (!open_error.isEmpty()) {
		if (!backend_->open_log.isEmpty() && backend_->log_callback)
			backend_->log_callback(1, backend_->open_log);
		throw open_error;
	}
	is_open = true;
}

void FakeDevice::close()
{
	is_open = false;
}

void FakeDevice::start()
{
	start_count++;
}

vector<backend::DeviceAction> FakeDevice::actions() const
{
	return action_list;
}

void FakeDevice::run_action(const string &id)
{
	for (const backend::DeviceAction &action : action_list)
		if (action.id == id) {
			actions_run.push_back(id);
			return;
		}

	throw Error("The device has no action named " + id);
}

vector<DeviceMode> FakeDevice::modes() const
{
	return vector<DeviceMode>();
}

int FakeDevice::mode() const
{
	return 0;
}

void FakeDevice::set_mode(int)
{
}

bool FakeDevice::set_continuous(bool enable)
{
	if (enable && !supports_continuous)
		return false;

	continuous = enable;
	return true;
}

void FakeDevice::run()
{
	run_count++;
	stop_count = 0;
	triggered_runs.push_back(!trigger_.empty());

	if (sink_ && script)
		script(*sink_);
}

void FakeDevice::stop()
{
	stop_count++;
	if (end_on_stop && sink_) {
		if (before_end)
			before_end();
		sink_->feed_end();
	}
}

bool FakeDevice::is_valid() const
{
	return true;
}

vector<shared_ptr<Channel>> FakeDevice::channels() const
{
	return channels_;
}

vector<shared_ptr<ChannelGroup>> FakeDevice::channel_groups() const
{
	return vector<shared_ptr<ChannelGroup>>();
}

vector<shared_ptr<ConfigItem>> FakeDevice::config_items() const
{
	return config_items_;
}

set<Capability> FakeDevice::capabilities() const
{
	set<Capability> result;
	if (supports_continuous)
		result.insert(Capability::ContinuousCapture);
	return result;
}

vector<TriggerMatch> FakeDevice::trigger_matches() const
{
	return {TriggerMatch::Zero, TriggerMatch::One, TriggerMatch::Rising,
		TriggerMatch::Falling, TriggerMatch::Edge};
}

TriggerSpec FakeDevice::trigger() const
{
	return trigger_;
}

void FakeDevice::set_trigger(const TriggerSpec &spec)
{
	trigger_ = spec;
}

void FakeDevice::set_data_sink(DataSink *sink)
{
	sink_ = sink;
}

string FakeBackend::name() const
{
	return "fake";
}

vector<DriverInfo> FakeBackend::drivers() const
{
	vector<DriverInfo> result;
	for (const string &name : driver_names)
		result.push_back({name, "Fake driver"});
	return result;
}

vector<string> FakeBackend::superseded_drivers() const
{
	return superseded;
}

void FakeBackend::set_device_list_changed_callback(
	std::function<void ()> callback)
{
	device_list_changed = callback;
}

bool FakeBackend::handles_file(const string &file_name) const
{
	return !handled_extension.empty() &&
		(file_name.size() >= handled_extension.size()) &&
		(file_name.compare(file_name.size() - handled_extension.size(),
			handled_extension.size(), handled_extension) == 0);
}

vector<pair<QString, QString>> FakeBackend::session_file_filters() const
{
	return vector<pair<QString, QString>>();
}

vector<pair<string, string>> FakeBackend::serial_ports(const string&) const
{
	return vector<pair<string, string>>();
}

list<shared_ptr<Device>> FakeBackend::scan(const string &driver,
	const vector<string> &options)
{
	list<shared_ptr<Device>> result;

	scanned_drivers.push_back(driver);

	if (driver != "fake")
		return result;

	if (!scan_warning.isEmpty() && log_callback)
		log_callback(2, scan_warning);

	last_scan_options = options;

	result.push_back(make_shared<FakeDevice>(this, "LA8", 8, 0));
	result.push_back(make_shared<FakeDevice>(this, "MSO", 8, 2));

	return result;
}

vector<shared_ptr<FileFormat>> FakeBackend::input_formats() const
{
	return vector<shared_ptr<FileFormat>>();
}

vector<shared_ptr<FileFormat>> FakeBackend::output_formats() const
{
	return vector<shared_ptr<FileFormat>>();
}

shared_ptr<FileFormat> FakeBackend::input_format_match(const string&) const
{
	return nullptr;
}

shared_ptr<Device> FakeBackend::create_session_file(const string&)
{
	throw Error("Not supported");
}

shared_ptr<Device> FakeBackend::create_input_file(const string&,
	const shared_ptr<FileFormat>&, const map<string, Glib::VariantBase>&)
{
	throw Error("Not supported");
}

shared_ptr<Device> FakeBackend::restore_input_file(QSettings&)
{
	throw Error("Not supported");
}

shared_ptr<FileWriter> FakeBackend::create_writer(const shared_ptr<FileFormat>&,
	const string&, const shared_ptr<Device>&,
	const map<string, Glib::VariantBase>&, uint64_t, const Glib::DateTime&)
{
	throw Error("Not supported");
}

int FakeBackend::log_level() const
{
	return 0;
}

void FakeBackend::set_log_level(int)
{
}

void FakeBackend::set_log_callback(LogCallback callback)
{
	log_callback = callback;
}

vector<pair<QString, QString>> FakeBackend::version_info() const
{
	return vector<pair<QString, QString>>();
}

vector<QString> FakeBackend::firmware_paths() const
{
	return vector<QString>();
}

vector<pair<QString, QString>> FakeBackend::driver_list() const
{
	return {{"fake", "Fake driver"}};
}

} // namespace test
} // namespace pv
