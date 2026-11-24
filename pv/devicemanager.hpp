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

#ifndef PULSEVIEW_PV_DEVICEMANAGER_HPP
#define PULSEVIEW_PV_DEVICEMANAGER_HPP

#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using std::function;
using std::list;
using std::map;
using std::set;
using std::shared_ptr;
using std::string;
using std::vector;


namespace pv {

namespace backend {
class Backend;
class Device;
class FileFormat;
}

class Session;

class DeviceManager
{
public:
	DeviceManager(vector< shared_ptr<backend::Backend> > backends,
		std::string driver, bool do_scan);

	~DeviceManager();

	const vector< shared_ptr<backend::Backend> >& backends() const;

	backend::Backend& file_backend() const;

	backend::Backend& backend_for_file(const string &file_name) const;

	shared_ptr<backend::Device> create_session_file(const string &file_name) const;

	void add_device_list_listener(function<void ()> listener);

	void rescan_backend(backend::Backend *backend);

	shared_ptr<backend::FileFormat> output_format(const string &name) const;

	const list< shared_ptr<backend::Device> >& devices() const;

	shared_ptr<backend::Device> user_spec_device() const;

	list< shared_ptr<backend::Device> > driver_scan(
		backend::Backend *backend, const string &driver,
		const vector<string> &options);

	const map<string, string> get_device_info(
		const shared_ptr<backend::Device> device);

	const shared_ptr<backend::Device> find_device_from_info(
		const map<string, string> search_info);

private:
	bool compare_devices(shared_ptr<backend::Device> a,
		shared_ptr<backend::Device> b);

	bool driver_superseded(const backend::Backend *backend,
		const string &driver) const;

protected:
	vector< shared_ptr<backend::Backend> > backends_;
	list< shared_ptr<backend::Device> > devices_;
	shared_ptr<backend::Device> user_spec_device_;
	vector< function<void ()> > device_list_listeners_;
};

} // namespace pv

#endif // PULSEVIEW_PV_DEVICEMANAGER_HPP
