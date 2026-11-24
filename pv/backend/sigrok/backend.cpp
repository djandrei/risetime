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
#include "sigrokbackend.hpp"

#include <cassert>

#include <QApplication>
#include <QDebug>

#ifdef ANDROID
#include <libsigrokandroidutils/libsigrokandroidutils.h>
#include "android/assetreader.hpp"
#endif

using std::dynamic_pointer_cast;
using std::list;
using std::make_shared;
using std::map;
using std::pair;
using std::set;
using std::shared_ptr;
using std::string;
using std::vector;

namespace pv {
namespace backend {
namespace sigrok {

static LogCallback log_callback;
static sr_log_callback prev_sr_log_cb;
static void *prev_sr_log_cb_data;

static int log_sr(void *cb_data, int loglevel, const char *format, va_list args)
{
	va_list args2;

	(void)cb_data;

	va_copy(args2, args);
	if (prev_sr_log_cb)
		prev_sr_log_cb(prev_sr_log_cb_data, loglevel, format, args2);
	va_end(args2);

	char *text = g_strdup_vprintf(format, args);
	if (log_callback)
		log_callback(loglevel, QString::fromUtf8(text));
	g_free(text);

	return SR_OK;
}

shared_ptr<Backend> create_backend()
{
	return make_shared<SigrokBackend>();
}

SigrokBackend::SigrokBackend() :
	context_(::sigrok::Context::create())
{
#ifdef ANDROID
	static pv::AndroidAssetReader asset_reader;
	context_->set_resource_reader(&asset_reader);
#endif
}

SigrokBackend::~SigrokBackend()
{
	set_log_callback(nullptr);
}

shared_ptr<::sigrok::Context> SigrokBackend::context() const
{
	return context_;
}

string SigrokBackend::name() const
{
	return "sigrok";
}

bool SigrokBackend::driver_supported(shared_ptr<::sigrok::Driver> driver)
{
	const auto keys = driver->config_keys();

	return keys.count(::sigrok::ConfigKey::LOGIC_ANALYZER) |
		keys.count(::sigrok::ConfigKey::OSCILLOSCOPE);
}

vector<DriverInfo> SigrokBackend::drivers() const
{
	vector<DriverInfo> result;

	for (auto &entry : context_->drivers()) {
		const shared_ptr<::sigrok::Driver> &driver = entry.second;
		if (!driver_supported(driver))
			continue;

		result.push_back({entry.first, driver->long_name()});
	}

	return result;
}

vector<pair<string, string>> SigrokBackend::serial_ports(
	const string &driver) const
{
	vector<pair<string, string>> result;

	const map<string, shared_ptr<::sigrok::Driver>> drivers = context_->drivers();
	const auto iter = drivers.find(driver);
	if (iter == drivers.end())
		return result;

	for (auto &serial : context_->serials(iter->second))
		result.emplace_back(serial.first, serial.second);

	return result;
}

list<shared_ptr<Device>> SigrokBackend::scan(const string &driver,
	const vector<string> &options)
{
	list<shared_ptr<Device>> result;

	const map<string, shared_ptr<::sigrok::Driver>> drivers = context_->drivers();
	const auto iter = drivers.find(driver);
	if (iter == drivers.end())
		return result;

	const shared_ptr<::sigrok::Driver> &sr_driver = iter->second;
	if (!driver_supported(sr_driver))
		return result;

	map<const ::sigrok::ConfigKey *, Glib::VariantBase> drvopts;
	const set<const ::sigrok::ConfigKey *> driver_opts = sr_driver->scan_options();

	for (auto &entry : options) {
		string key, val;
		size_t pos = entry.find("=");
		if (pos == std::string::npos) {
			key = entry;
			val = "";
		} else {
			key = entry.substr(0, pos);
			val = entry.substr(pos + 1);
		}

		const ::sigrok::ConfigKey *cfg;
		try {
			cfg = ::sigrok::ConfigKey::get_by_identifier(key);
			if (!cfg)
				continue;
			if (driver_opts.find(cfg) == driver_opts.end())
				continue;
		} catch (...) {
			continue;
		}
		drvopts[cfg] = cfg->parse_string(val);
	}

	try {
		auto devices = sr_driver->scan(drvopts);

		for (shared_ptr<::sigrok::HardwareDevice> &device : devices)
			result.push_back(make_shared<HardwareDevice>(this, device));
	} catch (const ::sigrok::Error &e) {
		qWarning() << QApplication::tr("Error when scanning device driver '%1': %2").
			arg(QString::fromStdString(driver), e.what());
	}

	return result;
}

vector<string> SigrokBackend::superseded_drivers() const
{
	return vector<string>();
}

void SigrokBackend::set_device_list_changed_callback(
	std::function<void ()> callback)
{
	(void)callback;
}

bool SigrokBackend::handles_file(const string &file_name) const
{
	(void)file_name;

	return false;
}

vector<pair<QString, QString>> SigrokBackend::session_file_filters() const
{
	return {{QApplication::tr("sigrok Sessions"), "*.sr"}};
}

vector<shared_ptr<FileFormat>> SigrokBackend::input_formats() const
{
	if (input_formats_.empty())
		for (auto &entry : context_->input_formats())
			input_formats_.push_back(
				make_shared<SigrokInputFormat>(entry.second));

	return input_formats_;
}

vector<shared_ptr<FileFormat>> SigrokBackend::output_formats() const
{
	if (output_formats_.empty())
		for (auto &entry : context_->output_formats())
			output_formats_.push_back(
				make_shared<SigrokOutputFormat>(entry.second));

	return output_formats_;
}

shared_ptr<FileFormat> SigrokBackend::input_format_match(
	const string &file_name) const
{
	shared_ptr<::sigrok::InputFormat> match;

	try {
		match = context_->input_format_match(file_name);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}

	if (!match)
		return nullptr;

	for (const shared_ptr<FileFormat> &format : input_formats())
		if (format->name() == match->name())
			return format;

	return nullptr;
}

shared_ptr<Device> SigrokBackend::create_session_file(const string &file_name)
{
	return make_shared<SessionFile>(this, file_name);
}

shared_ptr<Device> SigrokBackend::create_input_file(const string &file_name,
	const shared_ptr<FileFormat> &format,
	const map<string, Glib::VariantBase> &options)
{
	const shared_ptr<SigrokInputFormat> sr_format =
		dynamic_pointer_cast<SigrokInputFormat>(format);
	assert(sr_format);

	return make_shared<InputFile>(this, file_name, sr_format->sr_format(),
		options);
}

shared_ptr<Device> SigrokBackend::restore_input_file(QSettings &settings)
{
	return make_shared<InputFile>(this, settings);
}

shared_ptr<FileWriter> SigrokBackend::create_writer(
	const shared_ptr<FileFormat> &format, const string &file_name,
	const shared_ptr<Device> &device,
	const map<string, Glib::VariantBase> &options,
	uint64_t samplerate, const Glib::DateTime &start_time)
{
	const shared_ptr<SigrokOutputFormat> sr_format =
		dynamic_pointer_cast<SigrokOutputFormat>(format);
	assert(sr_format);

	const shared_ptr<SigrokDevice> sr_device =
		dynamic_pointer_cast<SigrokDevice>(device);
	if (sr_device)
		return make_shared<SigrokFileWriter>(context_, sr_format->sr_format(),
			file_name, sr_device->sr_device(), options, samplerate, start_time);

	try {
		const map<string, string> info = device->info();
		const auto value = [&](const char *key) {
			const auto iter = info.find(key);
			return (iter == info.end()) ? string() : iter->second;
		};

		const shared_ptr<::sigrok::UserDevice> user_device =
			context_->create_user_device(value("vendor"), value("model"),
				value("version"));

		map<Channel*, shared_ptr<::sigrok::Channel>> channel_map;
		for (const shared_ptr<Channel> &channel : device->channels()) {
			const shared_ptr<::sigrok::Channel> sr_channel =
				user_device->add_channel(channel->index(),
					(channel->type() == ChannelType::Logic) ?
						::sigrok::ChannelType::LOGIC :
						::sigrok::ChannelType::ANALOG,
					channel->name());
			sr_channel->set_enabled(channel->enabled());
			channel_map[channel.get()] = sr_channel;
		}

		const shared_ptr<SigrokFileWriter> writer =
			make_shared<SigrokFileWriter>(context_, sr_format->sr_format(),
				file_name, user_device, options, samplerate, start_time);
		writer->channel_map = channel_map;
		return writer;
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

int SigrokBackend::log_level() const
{
	return sr_log_loglevel_get();
}

void SigrokBackend::set_log_level(int level)
{
	sr_log_loglevel_set(level);
}

void SigrokBackend::set_log_callback(LogCallback callback)
{
	if (callback && !log_callback) {
		sr_log_callback_get(&prev_sr_log_cb, &prev_sr_log_cb_data);
		sr_log_callback_set(log_sr, nullptr);
	}

	if (!callback && log_callback) {
		if (prev_sr_log_cb)
			sr_log_callback_set(prev_sr_log_cb, prev_sr_log_cb_data);
		prev_sr_log_cb = nullptr;
		prev_sr_log_cb_data = nullptr;
	}

	log_callback = callback;
}

vector<pair<QString, QString>> SigrokBackend::version_info() const
{
	vector<pair<QString, QString>> result;

	result.emplace_back("libsigrok", QString("%1/%2 (rt: %3/%4)")
		.arg(SR_PACKAGE_VERSION_STRING, SR_LIB_VERSION_STRING,
		sr_package_version_string_get(), sr_lib_version_string_get()));

	GSList *l_orig = sr_buildinfo_libs_get();
	for (GSList *l = l_orig; l; l = l->next) {
		GSList *m = (GSList *)l->data;
		const char *lib = (const char *)m->data;
		const char *version = (const char *)m->next->data;
		result.emplace_back(QString(" - %1").arg(QString(lib)), QString(version));
		g_slist_free_full(m, g_free);
	}
	g_slist_free(l_orig);

	char *host = sr_buildinfo_host_get();
	result.emplace_back(" - Host", QString(host));
	g_free(host);

	char *scpi_backends = sr_buildinfo_scpi_backends_get();
	result.emplace_back(" - SCPI backends", QString(scpi_backends));
	g_free(scpi_backends);

	return result;
}

vector<QString> SigrokBackend::firmware_paths() const
{
	vector<QString> result;

	GSList *l_orig = sr_resourcepaths_get(SR_RESOURCE_FIRMWARE);
	for (GSList *l = l_orig; l; l = l->next)
		result.emplace_back((char*)l->data);
	g_slist_free_full(l_orig, g_free);

	return result;
}

vector<pair<QString, QString>> SigrokBackend::driver_list() const
{
	vector<pair<QString, QString>> result;

	for (auto &entry : context_->drivers())
		if (driver_supported(entry.second))
			result.emplace_back(QString::fromUtf8(entry.first.c_str()),
				QString::fromUtf8(entry.second->long_name().c_str()));

	return result;
}

} // namespace sigrok
} // namespace backend
} // namespace pv
