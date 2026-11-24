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

#include <QApplication>
#include <QDebug>

using std::dynamic_pointer_cast;
using std::function;
using std::list;
using std::lock_guard;
using std::make_shared;
using std::map;
using std::mutex;
using std::pair;
using std::shared_ptr;
using std::string;
using std::vector;

namespace pv {
namespace backend {
namespace dsl {

static const char *const DemoDeviceName = "Demo Device";
static const char *const DriverName = "dsl";

static DslBackend *instance = nullptr;

static void event_callback(int event)
{
	if (instance)
		instance->on_event(event);
}

static void datafeed_callback(const struct sr_dev_inst *sdi,
	const struct sr_datafeed_packet *packet)
{
	(void)sdi;

	if (instance && packet)
		instance->on_packet(packet);
}

static void log_receiver(const char *data, int length)
{
	if (instance)
		instance->on_log(data, length);
}

shared_ptr<Backend> create_backend(const Options &options)
{
	return make_shared<DslBackend>(options);
}

DslBackend::DslBackend(const Options &options) :
	options_(options),
	log_level_(XLOG_LEVEL_WARN),
	log_context_(nullptr),
	active_device_(nullptr)
{
	if (instance)
		throw Error("The DreamSourceLab backend can only be created once");

	log_context_ = xlog_new2(0);
	if (log_context_) {
		int receiver_index = 0;
		xlog_add_receiver(log_context_, log_receiver, &receiver_index);
		xlog_set_level(log_context_, log_level_);
		ds_log_set_context(log_context_);
	}
	ds_log_level(log_level_);

	if (ds_lib_init() != SR_OK)
		throw Error("Initialising the DreamSourceLab device library failed");

	instance = this;

	if (!options_.firmware_dir.empty())
		ds_set_firmware_resource_dir(options_.firmware_dir.c_str());
	if (!options_.user_data_dir.empty())
		ds_set_user_data_dir(options_.user_data_dir.c_str());

	ds_set_event_callback(event_callback);
	ds_set_datafeed_callback(datafeed_callback);
}

DslBackend::~DslBackend()
{
	ds_set_event_callback(nullptr);
	ds_set_datafeed_callback(nullptr);

	ds_lib_exit();

	instance = nullptr;

	if (log_context_)
		xlog_free(log_context_);
}

void DslBackend::acquire(DslDevice *device)
{
	lock_guard<mutex> lock(mutex_);

	if (active_device_ && (active_device_ != device))
		throw Error("Only one DreamSourceLab device or .dsl file can be "
			"open at a time. Close \"" + active_device_->full_name() +
			"\" first.");

	active_device_ = device;
}

void DslBackend::release(DslDevice *device)
{
	lock_guard<mutex> lock(mutex_);

	if (active_device_ == device)
		active_device_ = nullptr;
}

DslDevice* DslBackend::active_device() const
{
	lock_guard<mutex> lock(mutex_);
	return active_device_;
}

void DslBackend::on_event(int event)
{
	switch (event) {
	case DS_EV_NEW_DEVICE_ATTACH:
	case DS_EV_CURRENT_DEVICE_DETACH:
	case DS_EV_INACTIVE_DEVICE_DETACH:
	{
		function<void ()> callback;
		{
			lock_guard<mutex> lock(mutex_);
			callback = device_list_changed_;
		}
		if (callback)
			callback();
		break;
	}

	case DS_EV_COLLECT_TASK_END:
	case DS_EV_COLLECT_TASK_END_BY_ERROR:
	case DS_EV_COLLECT_TASK_END_BY_DETACHED:
	{
		DslDevice *const device = active_device();
		if (device)
			device->on_collect_end(event != DS_EV_COLLECT_TASK_END);
		break;
	}

	case DS_EV_DEVICE_SPEED_NOT_MATCH:
		qWarning() << QApplication::tr("The DreamSourceLab device is a USB 3.0 "
			"device connected to a USB 2.0 port. Its sample rate is limited.");
		break;

	default:
		break;
	}
}

void DslBackend::on_packet(const struct sr_datafeed_packet *packet)
{
	DslDevice *const device = active_device();
	if (device)
		device->on_packet(packet);
}

void DslBackend::on_log(const char *data, int length)
{
	LogCallback callback;
	{
		lock_guard<mutex> lock(mutex_);
		callback = log_callback_;
	}

	if (callback && data && (length > 0))
		callback(log_level_, QString::fromUtf8(data, length).trimmed());
}

string DslBackend::name() const
{
	return "dsl";
}

vector<DriverInfo> DslBackend::drivers() const
{
	return {{DriverName, "DreamSourceLab DSLogic / DSCope"}};
}

vector<pair<string, string>> DslBackend::serial_ports(const string&) const
{
	return vector<pair<string, string>>();
}

list<shared_ptr<Device>> DslBackend::scan(const string &driver,
	const vector<string> &options)
{
	(void)options;

	list<shared_ptr<Device>> result;

	if (driver != DriverName)
		return result;

	ds_reload_device_list();

	struct ds_device_base_info *device_list = nullptr;
	int count = 0;
	if (ds_get_device_list(&device_list, &count) != SR_OK)
		return result;

	lock_guard<mutex> lock(mutex_);

	for (int i = 0; i < count; i++) {
		const ds_device_handle handle = device_list[i].handle;
		const string device_name = device_list[i].name;

		if ((device_name == DemoDeviceName) && !options_.expose_demo_device)
			continue;

		if (active_device_ && (active_device_->kind() == DeviceKind::SessionFile) &&
			(active_device_->handle() == handle))
			continue;

		shared_ptr<DslDevice> device = devices_[handle].lock();
		if (!device) {
			device = make_shared<DslDevice>(this, handle, device_name);
			devices_[handle] = device;
		}
		result.push_back(device);
	}

	free(device_list);

	for (auto iter = devices_.begin(); iter != devices_.end();) {
		if (iter->second.expired())
			iter = devices_.erase(iter);
		else
			++iter;
	}

	return result;
}

vector<string> DslBackend::superseded_drivers() const
{
	return {"dreamsourcelab-dslogic"};
}

void DslBackend::set_device_list_changed_callback(function<void ()> callback)
{
	lock_guard<mutex> lock(mutex_);
	device_list_changed_ = callback;
}

bool DslBackend::handles_file(const string &file_name) const
{
	const string extension = ".dsl";

	if (file_name.size() < extension.size())
		return false;

	string tail = file_name.substr(file_name.size() - extension.size());
	std::transform(tail.begin(), tail.end(), tail.begin(), ::tolower);

	return tail == extension;
}

vector<pair<QString, QString>> DslBackend::session_file_filters() const
{
	return {{QApplication::tr("DSView Sessions"), "*.dsl"}};
}

vector<shared_ptr<FileFormat>> DslBackend::input_formats() const
{
	return vector<shared_ptr<FileFormat>>();
}

vector<shared_ptr<FileFormat>> DslBackend::output_formats() const
{
	return vector<shared_ptr<FileFormat>>();
}

shared_ptr<FileFormat> DslBackend::input_format_match(const string&) const
{
	return nullptr;
}

shared_ptr<Device> DslBackend::create_session_file(const string &file_name)
{
	return make_shared<DslDevice>(this, file_name);
}

shared_ptr<Device> DslBackend::create_input_file(const string&,
	const shared_ptr<FileFormat>&, const map<string, Glib::VariantBase>&)
{
	throw Error("The DreamSourceLab backend has no import formats");
}

shared_ptr<Device> DslBackend::restore_input_file(QSettings&)
{
	throw Error("The DreamSourceLab backend has no import formats");
}

shared_ptr<FileWriter> DslBackend::create_writer(const shared_ptr<FileFormat>&,
	const string&, const shared_ptr<Device>&,
	const map<string, Glib::VariantBase>&, uint64_t, const Glib::DateTime&)
{
	throw Error("The DreamSourceLab backend cannot write files");
}

int DslBackend::log_level() const
{
	return log_level_;
}

void DslBackend::set_log_level(int level)
{
	log_level_ = level;
	ds_log_level(level);
}

void DslBackend::set_log_callback(LogCallback callback)
{
	lock_guard<mutex> lock(mutex_);
	log_callback_ = callback;
}

vector<pair<QString, QString>> DslBackend::version_info() const
{
	return {{"libsigrok4DSL", QString("%1 (DSView)").arg(SR_PACKAGE_VERSION_STRING)}};
}

vector<QString> DslBackend::firmware_paths() const
{
	vector<QString> result;

	if (!options_.firmware_dir.empty())
		result.push_back(QString::fromStdString(options_.firmware_dir));

	return result;
}

vector<pair<QString, QString>> DslBackend::driver_list() const
{
	return {{DriverName, "DreamSourceLab DSLogic / DSCope"}};
}

} // namespace dsl
} // namespace backend
} // namespace pv
