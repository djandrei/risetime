/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2013 Joel Holdsworth <joel@airwebreathe.org.uk>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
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

#include "devicemanager.hpp"
#include "session.hpp"

#include <cassert>
#include <functional>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

#include <QApplication>
#include <QDebug>
#include <QObject>
#include <QProgressDialog>

#include <boost/filesystem.hpp>

#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/util.hpp>

using std::bind;
using std::list;
using std::map;
using std::placeholders::_1;
using std::placeholders::_2;
using std::shared_ptr;
using std::string;
using std::unique_ptr;
using std::vector;

namespace pv {

DeviceManager::DeviceManager(vector< shared_ptr<backend::Backend> > backends,
	std::string driver, bool do_scan) :
	backends_(backends)
{
	int driver_count = 0;
	for (const shared_ptr<backend::Backend> &backend : backends_)
		driver_count += backend->drivers().size();

	unique_ptr<QProgressDialog> progress(new QProgressDialog("",
		QObject::tr("Cancel"), 0, driver_count + 1));
	progress->setWindowModality(Qt::WindowModal);
	progress->setMinimumDuration(1);  // To show the dialog immediately

	int entry_num = 1;

	/*
	 * Check the presence of an optional user spec for device scans.
	 * Determine the driver name and options (in generic format) when
	 * applicable.
	 */
	std::string user_name;
	vector<std::string> user_opts;
	if (!driver.empty()) {
		user_opts = pv::util::split_string(driver, ":");
		user_name = user_opts.front();
		user_opts.erase(user_opts.begin());
	}

	/*
	 * Scan for devices. No specific options apply here, this is
	 * best effort auto detection.
	 */
	bool canceled = false;
	for (const shared_ptr<backend::Backend> &backend : backends_) {
		if (!do_scan || canceled)
			break;

		for (const backend::DriverInfo &entry : backend->drivers()) {
			if (driver_superseded(backend.get(), entry.name))
				continue;

			progress->setLabelText(QObject::tr("Scanning for devices that driver %1 can access...")
				.arg(QString::fromStdString(entry.name)));

			if (entry.name == user_name)
				continue;

			driver_scan(backend.get(), entry.name, vector<string>());

			progress->setValue(entry_num++);
			QApplication::processEvents();
			if (progress->wasCanceled()) {
				canceled = true;
				break;
			}
		}
	}

	/*
	 * Optionally run another scan with potentially more specific
	 * options when requested by the user. This is motivated by
	 * several different uses: It can find devices that are not
	 * covered by the above auto detection (UART, TCP). It can
	 * prefer one out of multiple found devices, and have this
	 * device pre-selected for new sessions upon user's request.
	 */
	user_spec_device_.reset();
	if (!driver.empty()) {
		for (const shared_ptr<backend::Backend> &backend : backends_) {
			bool has_driver = false;
			for (const backend::DriverInfo &entry : backend->drivers())
				has_driver |= (entry.name == user_name);
			if (!has_driver)
				continue;

			list< shared_ptr<backend::Device> > found =
				driver_scan(backend.get(), user_name, user_opts);
			if (!found.empty())
				user_spec_device_ = found.front();
			break;
		}
	}
	progress->setValue(entry_num++);

	for (const shared_ptr<backend::Backend> &backend : backends_) {
		backend::Backend *const raw_backend = backend.get();
		backend->set_device_list_changed_callback([this, raw_backend]() {
			QMetaObject::invokeMethod(qApp, [this, raw_backend]() {
				rescan_backend(raw_backend);
			}, Qt::QueuedConnection);
		});
	}
}

DeviceManager::~DeviceManager()
{
	for (const shared_ptr<backend::Backend> &backend : backends_)
		backend->set_device_list_changed_callback(nullptr);
}

const vector< shared_ptr<backend::Backend> >& DeviceManager::backends() const
{
	return backends_;
}

backend::Backend& DeviceManager::file_backend() const
{
	assert(!backends_.empty());
	return *backends_.front();
}

backend::Backend& DeviceManager::backend_for_file(const string &file_name) const
{
	for (const shared_ptr<backend::Backend> &backend : backends_)
		if (backend->handles_file(file_name))
			return *backend;

	return file_backend();
}

shared_ptr<backend::Device> DeviceManager::create_session_file(
	const string &file_name) const
{
	return backend_for_file(file_name).create_session_file(file_name);
}

void DeviceManager::add_device_list_listener(function<void ()> listener)
{
	device_list_listeners_.push_back(listener);
}

void DeviceManager::rescan_backend(backend::Backend *backend)
{
	for (const backend::DriverInfo &entry : backend->drivers())
		if (!driver_superseded(backend, entry.name))
			driver_scan(backend, entry.name, vector<string>());

	for (const function<void ()> &listener : device_list_listeners_)
		listener();
}

bool DeviceManager::driver_superseded(const backend::Backend *backend,
	const string &driver) const
{
	for (const shared_ptr<backend::Backend> &other : backends_) {
		if (other.get() == backend)
			continue;

		for (const string &superseded : other->superseded_drivers())
			if (superseded == driver)
				return true;
	}

	return false;
}

shared_ptr<backend::FileFormat> DeviceManager::output_format(
	const string &name) const
{
	for (const shared_ptr<backend::FileFormat> &format :
		file_backend().output_formats())
		if (format->name() == name)
			return format;

	return nullptr;
}

const list< shared_ptr<backend::Device> >& DeviceManager::devices() const
{
	return devices_;
}

/**
 * Get the device that was detected with user provided scan options.
 */
shared_ptr<backend::Device> DeviceManager::user_spec_device() const
{
	return user_spec_device_;
}

list< shared_ptr<backend::Device> > DeviceManager::driver_scan(
	backend::Backend *backend, const string &driver,
	const vector<string> &options)
{
	assert(backend);

	// Remove any device instances from this driver from the device
	// list. They will not be valid after the scan.
	devices_.remove_if([&](shared_ptr<backend::Device> device) {
		return device->backend() == backend &&
			device->driver_name() == driver; });

	list< shared_ptr<backend::Device> > driver_devices =
		backend->scan(driver, options);

	// Add the scanned devices to the main list, set display names and sort.
	devices_.insert(devices_.end(), driver_devices.begin(),
		driver_devices.end());
	devices_.sort(bind(&DeviceManager::compare_devices, this, _1, _2));
	driver_devices.sort(bind(
		&DeviceManager::compare_devices, this, _1, _2));

	return driver_devices;
}

const map<string, string> DeviceManager::get_device_info(
	shared_ptr<backend::Device> device)
{
	assert(device);

	return device->info();
}

const shared_ptr<backend::Device> DeviceManager::find_device_from_info(
	const map<string, string> search_info)
{
	shared_ptr<backend::Device> last_resort_dev;
	map<string, string> dev_info;

	for (shared_ptr<backend::Device> dev : devices_) {
		assert(dev);
		dev_info = get_device_info(dev);

		// If present, vendor and model always have to match.
		if (dev_info.count("vendor") > 0 && search_info.count("vendor") > 0)
			if (dev_info.at("vendor") != search_info.at("vendor"))
				continue;

		if (dev_info.count("model") > 0 && search_info.count("model") > 0)
			if (dev_info.at("model") != search_info.at("model"))
				continue;

		// Most unique match: vendor/model/serial_num (but don't match a S/N of 0)
		if ((dev_info.count("serial_num") > 0) && (dev_info.at("serial_num") != "0")
				&& search_info.count("serial_num") > 0)
			if (dev_info.at("serial_num") == search_info.at("serial_num") &&
					dev_info.at("serial_num") != "0")
				return dev;

		// Second best match: vendor/model/connection_id
		if (dev_info.count("connection_id") > 0 &&
			search_info.count("connection_id") > 0)
			if (dev_info.at("connection_id") == search_info.at("connection_id"))
				return dev;

		// Last resort: vendor/model/version
		if (dev_info.count("version") > 0 &&
			search_info.count("version") > 0)
			if (dev_info.at("version") == search_info.at("version") &&
					dev_info.at("version") != "0")
				return dev;

		// For this device, we merely have a vendor/model match.
		last_resort_dev = dev;
	}

	// If there wasn't even a vendor/model/version match, we end up here.
	// This is usually the case for devices with only vendor/model data.
	// The selected device may be wrong with multiple such devices attached
	// but it is the best we can do at this point. After all, there may be
	// only one such device and we do want to select it in this case.
	return last_resort_dev;
}

bool DeviceManager::compare_devices(shared_ptr<backend::Device> a,
	shared_ptr<backend::Device> b)
{
	assert(a);
	assert(b);
	return a->display_name(*this).compare(b->display_name(*this)) < 0;
}

} // namespace pv
