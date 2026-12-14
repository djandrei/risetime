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

#include "commands.hpp"

#include <algorithm>
#include <cmath>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTextStream>
#include <QThread>

#include <config.h>

#include <pv/devicemanager.hpp>
#include <pv/session.hpp>
#include <pv/storesession.hpp>
#include <pv/util.hpp>
#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/backend/trigger.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/data/signaldata.hpp>

#include "tokenstore.hpp"

#ifdef ENABLE_DECODE
#include <libsigrokdecode/libsigrokdecode.h>
#include <pv/data/decodesignal.hpp>
#include <pv/data/decode/annotation.hpp>
#include <pv/data/decode/decoder.hpp>
#include <pv/data/decode/row.hpp>
#endif

using std::map;
using std::shared_ptr;
using std::string;
using std::vector;

using pv::backend::Capability;
using pv::backend::ConfigId;
using pv::backend::Device;
using pv::backend::Error;

namespace pv {
namespace automation {

const char *const InterfaceVersion = "2.0.0";

const char *const ErrorInvalidRequest = "invalid_request";
const char *const ErrorDeviceMissing = "device_missing";
const char *const ErrorDevice = "device_error";
const char *const ErrorOutOfMemory = "out_of_memory";
const char *const ErrorLoadFailed = "load_failed";
const char *const ErrorExportFailed = "export_failed";
const char *const ErrorForbidden = "forbidden";

static const int DefaultWaitTimeout = 60000;
static const int DecodeWaitTimeout = 120000;

static const QStringList TableColumns =
	{"sample", "time", "decoder", "row", "class", "value"};

static const QStringList TriggerConditions =
	{"low", "high", "rising", "falling", "edge"};

static bool fail(CommandError &error, const char *error_class,
	const QString &message)
{
	error.error_class = error_class;
	error.message = message;
	return false;
}

static bool samplerate_allowed(const Device &device, uint64_t samplerate,
	QString &allowed)
{
	if (!device.config_can_list(ConfigId::Samplerate))
		return true;

	const Glib::VariantContainerBase container =
		device.config_list(ConfigId::Samplerate);
	GVariant *const list = const_cast<GVariant*>(container.gobj());
	GVariant *values = nullptr, *steps = nullptr;

	if (g_variant_is_of_type(list, G_VARIANT_TYPE("at")))
		values = g_variant_ref(list);
	else if (g_variant_is_of_type(list, G_VARIANT_TYPE_VARDICT)) {
		values = g_variant_lookup_value(list, "samplerates", G_VARIANT_TYPE("at"));
		steps = g_variant_lookup_value(list, "samplerate-steps",
			G_VARIANT_TYPE("at"));
	}

	bool result = !values && !steps;
	gsize count = 0;

	if (values) {
		const uint64_t *const elements = (const uint64_t*)
			g_variant_get_fixed_array(values, &count, sizeof(uint64_t));
		QStringList names;
		for (gsize i = 0; i < count; i++) {
			names << QString::number(elements[i]);
			result = result || (elements[i] == samplerate);
		}
		allowed = names.join(", ");
		g_variant_unref(values);
	}

	if (steps) {
		const uint64_t *const elements = (const uint64_t*)
			g_variant_get_fixed_array(steps, &count, sizeof(uint64_t));
		if (count == 3) {
			result = (samplerate >= elements[0]) && (samplerate <= elements[1]);
			allowed = QString("%1 to %2").arg(elements[0]).arg(elements[1]);
		}
		g_variant_unref(steps);
	}

	return result;
}

const vector<Command>& Commands::commands()
{
	static const Parameter capture_id = {"capture_id", "integer", true,
		"The number returned by start_capture or load_capture.", {}};

	static const vector<Command> list = {
		{"app_info", "Application version and automation interface version.", {}},
		{"list_devices", "Connected devices with identifier, name and driver.", {}},
		{"start_capture", "Open a session on a device and start a capture.", {
			{"device_id", "string", true, "Identifier from list_devices.", {}},
			{"mode", "string", true, "manual: runs until stop_capture; "
				"timed: runs for duration_ms or sample_count; "
				"triggered: waits for the trigger.",
				{"manual", "timed", "triggered"}},
			{"samplerate", "integer", false, "Sample rate in Hz.", {}},
			{"sample_count", "integer", false, "Number of samples to capture.", {}},
			{"duration_ms", "number", false, "Capture duration in milliseconds.", {}},
			{"channels", "array", false, "Names of the channels to enable; "
				"all others are disabled.", {}},
			{"buffer_mb", "integer", false, "Memory buffer size in megabytes.", {}},
			{"glitch_filters", "object", false, "Channel name to minimum "
				"pulse width in seconds.", {}},
			{"trigger", "object", false, "For mode triggered. "
				"{\"type\": \"simple\", \"conditions\": {channel: low|high|rising|"
				"falling|edge}} or {\"type\": \"pulse\", \"channel\": name, "
				"\"polarity\": high|low, \"min_us\": n, \"max_us\": n, "
				"\"before_ms\": n, \"after_ms\": n}.", {}}}},
		{"stop_capture", "Stop a running capture.", {capture_id}},
		{"wait_capture", "Wait until a capture has ended.", {capture_id,
			{"timeout_ms", "integer", false, "Longest time to wait; "
				"60000 if not given.", {}}}},
		{"load_capture", "Open a capture file in a new session.", {
			{"path", "string", true, "File to open.", {}}}},
		{"save_capture", "Save a capture as a sigrok session file.", {capture_id,
			{"path", "string", true, "File to write.", {}},
			{"overwrite", "boolean", false, "Replace the file if it exists; "
				"false if not given.", {}}}},
		{"close_capture", "Close a session.", {capture_id}},
		{"add_decoder", "Add a protocol decoder to a capture.", {capture_id,
			{"decoder", "string", true, "Decoder id, for example uart.", {}},
			{"channels", "object", false, "Decoder channel id to signal name.", {}},
			{"options", "object", false, "Decoder option id to value.", {}},
			{"stack_on", "integer", false, "decoder_id of a decoder added "
				"earlier, to stack this one on it.", {}}}},
		{"remove_decoder", "Remove a decoder stack from a capture.", {capture_id,
			{"decoder_id", "integer", true, "The number returned by add_decoder.", {}}}},
		{"export_raw_data", "Export the samples with a libsigrok output module.",
			{capture_id,
			{"path", "string", true, "File to write.", {}},
			{"format", "string", true, "Output module name, for example csv, "
				"vcd or binary.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}},
			{"downsample_ratio", "integer", false, "Keep every Nth sample.", {}},
			{"overwrite", "boolean", false, "Replace the file if it exists; "
				"false if not given.", {}}}},
		{"export_decoder_table", "Export a decoder's annotations as CSV.",
			{capture_id,
			{"decoder_id", "integer", true, "The number returned by add_decoder.", {}},
			{"path", "string", true, "File to write.", {}},
			{"columns", "array", false, "Columns to write, in order.", TableColumns},
			{"filter", "string", false, "Only rows containing this text.", {}},
			{"iso_timestamps", "boolean", false, "Write the time column as "
				"ISO 8601 UTC timestamps.", {}},
			{"overwrite", "boolean", false, "Replace the file if it exists; "
				"false if not given.", {}}}}
	};

	return list;
}

const Command* Commands::find_command(const QString &name)
{
	for (const Command &command : commands())
		if (command.name == name)
			return &command;

	return nullptr;
}

QJsonObject Commands::input_schema(const Command &command)
{
	QJsonObject properties;
	QJsonArray required;

	for (const Parameter &parameter : command.parameters) {
		QJsonObject property;
		property["type"] = parameter.type;
		property["description"] = parameter.description;

		if (!parameter.allowed.isEmpty()) {
			if (parameter.type == "array") {
				QJsonObject items;
				items["type"] = "string";
				items["enum"] = QJsonArray::fromStringList(parameter.allowed);
				property["items"] = items;
			} else
				property["enum"] = QJsonArray::fromStringList(parameter.allowed);
		}

		properties[parameter.name] = property;
		if (parameter.required)
			required.append(parameter.name);
	}

	QJsonObject schema;
	schema["type"] = "object";
	schema["properties"] = properties;
	schema["required"] = required;
	schema["additionalProperties"] = false;

	return schema;
}

static bool has_type(const QJsonValue &value, const QString &type)
{
	if (type == "string")
		return value.isString();
	if (type == "boolean")
		return value.isBool();
	if (type == "array")
		return value.isArray();
	if (type == "object")
		return value.isObject();
	if (type == "number")
		return value.isDouble();
	if (type == "integer")
		return value.isDouble() &&
			(std::floor(value.toDouble()) == value.toDouble());

	return false;
}

bool Commands::validate(const Command &command, const QJsonObject &parameters,
	CommandError &error)
{
	QStringList names;
	for (const Parameter &parameter : command.parameters)
		names << parameter.name;

	for (const QString &key : parameters.keys())
		if (!names.contains(key))
			return fail(error, ErrorInvalidRequest, names.isEmpty() ?
				tr("%1: unknown parameter; the command takes none.").arg(key) :
				tr("%1: unknown parameter; allowed are %2.").arg(key,
					names.join(", ")));

	for (const Parameter &parameter : command.parameters) {
		if (!parameters.contains(parameter.name)) {
			if (parameter.required)
				return fail(error, ErrorInvalidRequest,
					tr("%1: the parameter is required.").arg(parameter.name));
			continue;
		}

		const QJsonValue value = parameters.value(parameter.name);
		if (!has_type(value, parameter.type))
			return fail(error, ErrorInvalidRequest,
				tr("%1: the value must be of type %2.").arg(parameter.name,
					parameter.type));

		if (parameter.allowed.isEmpty())
			continue;

		QStringList given;
		if (value.isArray()) {
			for (const QJsonValue entry : value.toArray())
				given << (entry.isString() ? entry.toString() : QString());
		} else
			given << value.toString();

		for (const QString &entry : given)
			if (!parameter.allowed.contains(entry))
				return fail(error, ErrorInvalidRequest,
					tr("%1: \"%2\" is not allowed; allowed are %3.").arg(
						parameter.name, entry, parameter.allowed.join(", ")));
	}

	return true;
}

Commands::Commands(DeviceManager &device_manager, SessionHost &host) :
	device_manager_(device_manager),
	host_(host),
	next_capture_id_(1),
	next_decoder_id_(1)
{
	handlers_["app_info"] = &Commands::app_info;
	handlers_["list_devices"] = &Commands::list_devices;
	handlers_["start_capture"] = &Commands::start_capture;
	handlers_["stop_capture"] = &Commands::stop_capture;
	handlers_["wait_capture"] = &Commands::wait_capture;
	handlers_["load_capture"] = &Commands::load_capture;
	handlers_["save_capture"] = &Commands::save_capture;
	handlers_["close_capture"] = &Commands::close_capture;
	handlers_["add_decoder"] = &Commands::add_decoder;
	handlers_["remove_decoder"] = &Commands::remove_decoder;
	handlers_["export_raw_data"] = &Commands::export_raw_data;
	handlers_["export_decoder_table"] = &Commands::export_decoder_table;
}

Commands::~Commands()
{
	for (auto &entry : captures_)
		entry.second.session->stop_capture();
}

Caller Caller::unrestricted()
{
	Caller caller;
	caller.name = "in-process";
	caller.scopes = TokenStore::all_scopes();
	caller.restricted = false;
	return caller;
}

bool Caller::has_scope(const QString &scope) const
{
	return !restricted || scopes.contains(scope);
}

QString Commands::scope_of(const QString &name)
{
	static const map<QString, QString> scopes = {
		{"app_info", ScopeRead},
		{"list_devices", ScopeRead},
		{"wait_capture", ScopeRead},
		{"start_capture", ScopeCapture},
		{"stop_capture", ScopeCapture},
		{"close_capture", ScopeCapture},
		{"add_decoder", ScopeCapture},
		{"remove_decoder", ScopeCapture},
		{"load_capture", ScopeFiles},
		{"save_capture", ScopeFiles},
		{"export_raw_data", ScopeFiles},
		{"export_decoder_table", ScopeFiles}
	};

	const auto entry = scopes.find(name);
	return (entry == scopes.end()) ? QString(ScopeCapture) : entry->second;
}

QJsonValue Commands::execute(const QString &name,
	const QJsonObject &parameters, CommandError &error)
{
	return execute(name, parameters, error, Caller::unrestricted());
}

QJsonValue Commands::execute(const QString &name,
	const QJsonObject &parameters, CommandError &error, const Caller &caller)
{
	const Command *const command = find_command(name);
	if (!command) {
		fail(error, ErrorInvalidRequest, tr("Unknown command %1.").arg(name));
		return QJsonValue();
	}

	const QString scope = scope_of(name);
	if (!caller.has_scope(scope)) {
		fail(error, ErrorForbidden, tr("The token \"%1\" does not have the "
			"scope \"%2\" that %3 needs.").arg(caller.name, scope, name));
		return QJsonValue();
	}

	if (!validate(*command, parameters, error))
		return QJsonValue();

	// Commands that wait handle other requests meanwhile, so the caller is
	// saved and restored around each command.
	const Caller previous = caller_;
	caller_ = caller;

	QJsonValue result;
	try {
		result = (this->*handlers_.at(name))(parameters, error);
	} catch (const Error &e) {
		fail(error, ErrorDevice, e.what());
	} catch (const std::bad_alloc&) {
		fail(error, ErrorOutOfMemory, tr("Out of memory."));
	} catch (const std::exception &e) {
		fail(error, ErrorDevice, tr("Internal error: %1").arg(e.what()));
	}

	caller_ = previous;
	return error.failed() ? QJsonValue() : result;
}

static bool inside(const QString &path, const QString &folder)
{
	if (folder == "/")
		return path.startsWith("/");

	return (path == folder) || path.startsWith(folder + "/");
}

bool Commands::resolve_path(const QString &path, PathUse use, bool overwrite,
	QString &resolved, CommandError &error) const
{
	if (path.isEmpty())
		return fail(error, ErrorInvalidRequest, tr("path: the path is empty."));

	QString absolute = path;
	QString folder;

	if (caller_.restricted) {
		folder = QFileInfo(caller_.folder).canonicalFilePath();
		if (caller_.folder.isEmpty() || folder.isEmpty())
			return fail(error, ErrorForbidden, tr("path: the folder of the token "
				"\"%1\" (%2) does not exist.").arg(caller_.name, caller_.folder));
		absolute = QDir(folder).absoluteFilePath(path);
	}

	const QFileInfo info(absolute);

	if (use == PathUse::Read) {
		if (!info.exists())
			return fail(error, ErrorLoadFailed,
				tr("path: the file %1 does not exist.").arg(path));

		resolved = info.canonicalFilePath();
		if (caller_.restricted && !inside(resolved, folder))
			return fail(error, ErrorForbidden, tr("path: %1 is outside the "
				"folder %2 of the token \"%3\".").arg(path, folder, caller_.name));
		return true;
	}

	const QString parent = QFileInfo(info.absolutePath()).canonicalFilePath();
	if (parent.isEmpty())
		return fail(error, ErrorExportFailed,
			tr("path: the folder %1 does not exist.").arg(info.absolutePath()));

	if (caller_.restricted && !inside(parent, folder))
		return fail(error, ErrorForbidden, tr("path: %1 is outside the folder "
			"%2 of the token \"%3\".").arg(path, folder, caller_.name));

	resolved = QDir(parent).absoluteFilePath(info.fileName());
	const QFileInfo target(resolved);

	if (caller_.restricted && target.isSymLink())
		return fail(error, ErrorForbidden, tr("path: %1 is a symbolic link; "
			"files are not written through links.").arg(path));

	if ((target.exists() || target.isSymLink()) && !overwrite)
		return fail(error, ErrorExportFailed, tr("path: the file %1 exists; "
			"pass overwrite: true to replace it.").arg(path));

	if (target.isDir())
		return fail(error, ErrorExportFailed,
			tr("path: %1 is a folder.").arg(path));

	return true;
}

bool Commands::wait_until(const std::function<bool ()> &condition,
	int timeout_ms)
{
	QElapsedTimer timer;
	timer.start();

	while (!condition()) {
		if (timer.elapsed() > timeout_ms)
			return false;

		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		QThread::msleep(2);
	}

	return true;
}

uint64_t Commands::sample_count(const Session &session)
{
	uint64_t count = 0;

	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		if (base->logic_data())
			count = std::max(count, base->logic_data()->max_sample_count());
		if (base->analog_data())
			count = std::max(count, base->analog_data()->max_sample_count());
	}

	return count;
}

Commands::Capture* Commands::find_capture(const QJsonObject &parameters,
	CommandError &error)
{
	const int id = parameters.value("capture_id").toInt();
	const auto entry = captures_.find(id);

	if (entry == captures_.end()) {
		QStringList open;
		for (const auto &capture : captures_)
			open << QString::number(capture.first);
		fail(error, ErrorInvalidRequest, open.isEmpty() ?
			tr("capture_id: there is no capture %1; no capture is open.").arg(id) :
			tr("capture_id: there is no capture %1; open captures are %2.").arg(id)
				.arg(open.join(", ")));
		return nullptr;
	}

	return &entry->second;
}

int Commands::register_capture(const shared_ptr<Session> &session)
{
	Capture capture;
	capture.session = session;
	capture.mutex = std::make_shared<std::mutex>();
	capture.error = std::make_shared<QString>();
	capture.ended = std::make_shared<bool>(false);

	const shared_ptr<bool> ended = capture.ended;
	connect(session.get(), &Session::capture_state_changed, this,
		[ended](int state) {
			if (state == Session::Stopped)
				*ended = true;
		});

	const int id = next_capture_id_++;
	captures_[id] = capture;
	return id;
}

void Commands::run_capture(Capture &capture)
{
	*capture.ended = false;
	{
		std::lock_guard<std::mutex> lock(*capture.mutex);
		capture.error->clear();
	}

	const shared_ptr<std::mutex> mutex = capture.mutex;
	const shared_ptr<QString> message = capture.error;
	capture.session->start_capture([mutex, message](QString text) {
		std::lock_guard<std::mutex> lock(*mutex);
		*message = text.isEmpty() ? QString("The capture failed.") : text;
	});
}

QString Commands::capture_error(const Capture &capture) const
{
	std::lock_guard<std::mutex> lock(*capture.mutex);
	return *capture.error;
}

bool Commands::capture_finished(const Capture &capture) const
{
	return *capture.ended || !capture_error(capture).isEmpty();
}

QJsonValue Commands::app_info(const QJsonObject &parameters,
	CommandError &error)
{
	(void)parameters;
	(void)error;

	QJsonObject result;
	result["application"] = PV_TITLE;
	result["application_version"] = PV_VERSION_STRING;
	result["interface_version"] = InterfaceVersion;
	return result;
}

QJsonValue Commands::list_devices(const QJsonObject &parameters,
	CommandError &error)
{
	(void)parameters;
	(void)error;

	QJsonArray devices;
	int index = 0;
	for (const shared_ptr<Device> &device : device_manager_.devices()) {
		QJsonObject entry;
		entry["id"] = QString::number(index++);
		entry["name"] = QString::fromStdString(device->full_name());
		entry["driver"] = QString::fromStdString(device->driver_name());
		entry["is_demo"] = (device->driver_name() == "demo") ||
			QString::fromStdString(device->full_name()).contains("demo",
				Qt::CaseInsensitive);
		devices.append(entry);
	}

	QJsonObject result;
	result["devices"] = devices;
	return result;
}

bool Commands::configure_capture(Capture &capture,
	const QJsonObject &parameters, CommandError &error)
{
	Session &session = *capture.session;
	const shared_ptr<Device> device = session.device();
	const QString mode = parameters.value("mode").toString();

	QStringList channel_names;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases())
		channel_names << base->name();

	const auto find_signal = [&](const QString &name) {
		for (const shared_ptr<data::SignalBase> &base : session.signalbases())
			if (base->name() == name)
				return base;
		return shared_ptr<data::SignalBase>();
	};

	const auto unknown_channel = [&](const QString &parameter, const QString &name) {
		return fail(error, ErrorInvalidRequest,
			tr("%1: there is no channel \"%2\"; the channels are %3.").arg(
				parameter, name, channel_names.join(", ")));
	};

	if (parameters.contains("samplerate")) {
		const double samplerate = parameters.value("samplerate").toDouble();
		if (samplerate <= 0)
			return fail(error, ErrorInvalidRequest,
				tr("samplerate: the value must be greater than 0."));

		QString allowed;
		if (!samplerate_allowed(*device, (uint64_t)samplerate, allowed))
			return fail(error, ErrorInvalidRequest,
				tr("samplerate: the device does not accept %1 Hz; allowed are %2.")
					.arg((qulonglong)samplerate).arg(allowed));

		try {
			device->config_set(ConfigId::Samplerate,
				Glib::Variant<guint64>::create((guint64)samplerate));
		} catch (const Error &e) {
			return fail(error, ErrorInvalidRequest,
				tr("samplerate: the device does not accept %1 Hz (%2).")
					.arg((qulonglong)samplerate).arg(e.what()));
		}
	}

	if (parameters.contains("channels")) {
		QStringList wanted;
		for (const QJsonValue entry : parameters.value("channels").toArray()) {
			if (!entry.isString() || !find_signal(entry.toString()))
				return unknown_channel("channels", entry.toString());
			wanted << entry.toString();
		}
		if (wanted.isEmpty())
			return fail(error, ErrorInvalidRequest,
				tr("channels: at least one channel is needed; the channels "
					"are %1.").arg(channel_names.join(", ")));

		for (const shared_ptr<data::SignalBase> &base : session.signalbases())
			base->set_enabled(wanted.contains(base->name()));
	}

	const QJsonObject filters = parameters.value("glitch_filters").toObject();
	for (const QString &name : filters.keys()) {
		const shared_ptr<data::SignalBase> base = find_signal(name);
		if (!base || (base->type() != data::SignalBase::LogicChannel))
			return unknown_channel("glitch_filters", name);
		if (!filters.value(name).isDouble() || (filters.value(name).toDouble() < 0))
			return fail(error, ErrorInvalidRequest,
				tr("glitch_filters: the width for %1 must be a number of "
					"seconds, 0 or more.").arg(name));
		base->set_glitch_filter_width(filters.value(name).toDouble());
	}

	if (parameters.contains("buffer_mb")) {
		const int megabytes = parameters.value("buffer_mb").toInt();
		if ((megabytes < 1) || (megabytes > 65536))
			return fail(error, ErrorInvalidRequest,
				tr("buffer_mb: the value must be between 1 and 65536."));
		session.set_memory_limit(megabytes);
	}

	const double samplerate = device->config_can_get(ConfigId::Samplerate) ?
		device->read_config(ConfigId::Samplerate) : 0;

	uint64_t limit = 0;
	if (parameters.contains("sample_count")) {
		if (parameters.value("sample_count").toDouble() < 1)
			return fail(error, ErrorInvalidRequest,
				tr("sample_count: the value must be 1 or more."));
		limit = (uint64_t)parameters.value("sample_count").toDouble();
	} else if (parameters.contains("duration_ms")) {
		const double duration = parameters.value("duration_ms").toDouble();
		if ((duration <= 0) || (samplerate <= 0))
			return fail(error, ErrorInvalidRequest,
				tr("duration_ms: the value must be greater than 0 and the "
					"device must have a sample rate."));
		limit = std::max((uint64_t)1, (uint64_t)std::llround(
			duration * samplerate / 1000));
	}

	const bool continuous =
		device->capabilities().count(Capability::ContinuousCapture) > 0;
	const QJsonObject trigger = parameters.value("trigger").toObject();
	const QString trigger_type = trigger.value("type").toString();

	session.trigger_setup().kind = TriggerSetupSimple;
	device->set_trigger(backend::TriggerSpec());
	session.set_collect_mode(Session::CollectSingle);

	if (mode == "triggered") {
		if ((trigger_type != "simple") && (trigger_type != "pulse"))
			return fail(error, ErrorInvalidRequest,
				tr("trigger: the type must be given; allowed are simple, pulse."));
	} else if (parameters.contains("trigger"))
		return fail(error, ErrorInvalidRequest,
			tr("trigger: only allowed with mode triggered."));

	if (mode == "manual") {
		if (!continuous)
			return fail(error, ErrorDevice,
				tr("The device cannot capture without a sample limit; "
					"use mode timed."));
		session.set_collect_mode(Session::CollectLoop);
		return true;
	}

	if ((mode == "triggered") && (trigger_type == "pulse")) {
		if (!continuous)
			return fail(error, ErrorDevice,
				tr("The device cannot capture continuously, which a pulse "
					"trigger needs."));

		for (const QString &key : trigger.keys())
			if (!QStringList({"type", "channel", "polarity", "min_us", "max_us",
				"before_ms", "after_ms"}).contains(key))
				return fail(error, ErrorInvalidRequest,
					tr("trigger: unknown entry %1; allowed are type, channel, "
						"polarity, min_us, max_us, before_ms, after_ms.").arg(key));

		const shared_ptr<data::SignalBase> base =
			find_signal(trigger.value("channel").toString());
		if (!base || (base->type() != data::SignalBase::LogicChannel))
			return unknown_channel("trigger.channel",
				trigger.value("channel").toString());

		const QString polarity = trigger.value("polarity").toString("high");
		if ((polarity != "high") && (polarity != "low"))
			return fail(error, ErrorInvalidRequest,
				tr("trigger.polarity: \"%1\" is not allowed; allowed are "
					"high, low.").arg(polarity));

		for (const char *const key : {"min_us", "max_us", "before_ms", "after_ms"})
			if (trigger.contains(key) && (!trigger.value(key).isDouble() ||
				(trigger.value(key).toDouble() < 0)))
				return fail(error, ErrorInvalidRequest,
					tr("trigger.%1: the value must be a number, 0 or more.").arg(key));

		TriggerSetup &setup = session.trigger_setup();
		setup.kind = TriggerSetupPulse;
		setup.pulse_channel = base->logic_bit_index();
		setup.pulse_high = (polarity == "high");
		setup.pulse_min_us = trigger.value("min_us").toDouble(0);
		setup.pulse_max_us = trigger.value("max_us").toDouble(0);
		setup.pulse_linked.clear();
		setup.software_before_ms = (int)trigger.value("before_ms").toDouble(100);
		setup.software_after_ms = (int)trigger.value("after_ms").toDouble(100);
		return true;
	}

	if (limit == 0)
		return fail(error, ErrorInvalidRequest,
			tr("sample_count: this mode needs sample_count or duration_ms."));

	try {
		device->config_set(ConfigId::LimitSamples,
			Glib::Variant<guint64>::create(limit));
	} catch (const Error &e) {
		return fail(error, ErrorDevice,
			tr("The device does not accept a sample count of %1 (%2).")
				.arg((qulonglong)limit).arg(e.what()));
	}

	if (mode == "triggered") {
		const QJsonObject conditions = trigger.value("conditions").toObject();
		if (conditions.isEmpty())
			return fail(error, ErrorInvalidRequest,
				tr("trigger.conditions: at least one channel condition is "
					"needed; allowed conditions are %1.").arg(
						TriggerConditions.join(", ")));

		backend::TriggerSpec spec;
		spec.stages.emplace_back();

		for (const QString &name : conditions.keys()) {
			const shared_ptr<data::SignalBase> base = find_signal(name);
			if (!base || !base->channel())
				return unknown_channel("trigger.conditions", name);

			const int condition =
				TriggerConditions.indexOf(conditions.value(name).toString());
			if (condition < 0)
				return fail(error, ErrorInvalidRequest,
					tr("trigger.conditions: \"%1\" is not allowed for %2; "
						"allowed are %3.").arg(conditions.value(name).toString(),
						name, TriggerConditions.join(", ")));

			static const backend::TriggerMatch matches[] = {
				backend::TriggerMatch::Zero, backend::TriggerMatch::One,
				backend::TriggerMatch::Rising, backend::TriggerMatch::Falling,
				backend::TriggerMatch::Edge};
			spec.stages.back().push_back({base->channel(), matches[condition]});
		}

		device->set_trigger(spec);
	}

	return true;
}

QJsonValue Commands::start_capture(const QJsonObject &parameters,
	CommandError &error)
{
	bool is_number = false;
	const int index = parameters.value("device_id").toString().toInt(&is_number);

	shared_ptr<Device> device;
	QStringList ids;
	int position = 0;
	for (const shared_ptr<Device> &candidate : device_manager_.devices()) {
		ids << QString::number(position);
		if (is_number && (position == index))
			device = candidate;
		position++;
	}

	if (!device) {
		fail(error, ErrorDeviceMissing, ids.isEmpty() ?
			tr("device_id: there is no device \"%1\"; no device is connected.")
				.arg(parameters.value("device_id").toString()) :
			tr("device_id: there is no device \"%1\"; device ids are %2.")
				.arg(parameters.value("device_id").toString(), ids.join(", ")));
		return QJsonValue();
	}

	try {
		device->open();
		device->close();
	} catch (const Error &e) {
		fail(error, ErrorDevice,
			tr("The device could not be opened: %1").arg(e.what()));
		return QJsonValue();
	}

	const shared_ptr<Session> session = host_.create_session();
	try {
		session->set_device(device);
	} catch (const Error &e) {
		host_.close_session(session);
		fail(error, ErrorDevice, e.what());
		return QJsonValue();
	}

	if (!session->device() || !session->device()->is_valid()) {
		host_.close_session(session);
		fail(error, ErrorDevice, tr("The device could not be opened."));
		return QJsonValue();
	}

	const int id = register_capture(session);
	Capture &capture = captures_[id];

	bool configured = false;
	try {
		configured = configure_capture(capture, parameters, error);
	} catch (const Error &e) {
		fail(error, ErrorDevice, e.what());
	}

	if (!configured) {
		captures_.erase(id);
		host_.close_session(session);
		return QJsonValue();
	}

	run_capture(capture);

	QJsonObject result;
	result["capture_id"] = id;
	return result;
}

QJsonValue Commands::stop_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	capture->session->stop_capture();
	QCoreApplication::processEvents();

	QJsonObject result;
	result["samples"] = (double)sample_count(*capture->session);
	return result;
}

QJsonValue Commands::wait_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const int timeout = parameters.contains("timeout_ms") ?
		parameters.value("timeout_ms").toInt() : DefaultWaitTimeout;
	if (timeout < 0) {
		fail(error, ErrorInvalidRequest,
			tr("timeout_ms: the value must be 0 or more."));
		return QJsonValue();
	}

	const Capture snapshot = *capture;
	const bool finished = wait_until(
		[&]() { return capture_finished(snapshot); }, timeout);

	const QString message = capture_error(snapshot);
	if (!message.isEmpty()) {
		fail(error, message.contains("memory", Qt::CaseInsensitive) ?
			ErrorOutOfMemory : ErrorDevice, message);
		return QJsonValue();
	}

	QJsonObject result;
	result["finished"] = finished;
	result["samples"] = (double)sample_count(*snapshot.session);
	return result;
}

QJsonValue Commands::load_capture(const QJsonObject &parameters,
	CommandError &error)
{
	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Read,
		false, path, error))
		return QJsonValue();

	shared_ptr<Device> device;
	try {
		shared_ptr<backend::FileFormat> format;
		if (&device_manager_.backend_for_file(path.toStdString()) ==
			&device_manager_.file_backend())
			format = device_manager_.file_backend().input_format_match(
				path.toStdString());

		device = format ?
			device_manager_.file_backend().create_input_file(
				path.toStdString(), format, map<string, Glib::VariantBase>()) :
			device_manager_.create_session_file(path.toStdString());

		if (device) {
			device->open();
			device->close();
		}
	} catch (const Error &e) {
		fail(error, ErrorLoadFailed, tr("The file %1 could not be opened: %2")
			.arg(path, e.what()));
		return QJsonValue();
	}

	if (!device) {
		fail(error, ErrorLoadFailed, tr("The file %1 could not be opened.").arg(path));
		return QJsonValue();
	}

	const shared_ptr<Session> session = host_.create_session();
	try {
		session->set_device(device);
	} catch (const Error &e) {
		host_.close_session(session);
		fail(error, ErrorLoadFailed, tr("The file %1 could not be opened: %2")
			.arg(path, e.what()));
		return QJsonValue();
	}

	if (!session->device() || !session->device()->is_valid()) {
		host_.close_session(session);
		fail(error, ErrorLoadFailed, tr("The file %1 could not be opened.").arg(path));
		return QJsonValue();
	}

	const int id = register_capture(session);
	const Capture capture = captures_[id];
	captures_[id].session->set_name(QFileInfo(path).fileName());

	run_capture(captures_[id]);
	wait_until([&]() { return capture_finished(capture); }, DecodeWaitTimeout);
	session->stop_capture();
	QCoreApplication::processEvents();

	const QString message = capture_error(capture);
	if (!message.isEmpty() || (sample_count(*session) == 0)) {
		captures_.erase(id);
		host_.close_session(session);
		fail(error, ErrorLoadFailed, message.isEmpty() ?
			tr("The file %1 holds no samples.").arg(path) :
			tr("The file %1 could not be read: %2").arg(path, message));
		return QJsonValue();
	}

	QJsonArray channels;
	for (const shared_ptr<data::SignalBase> &base : session->signalbases())
		channels.append(base->name());

	QJsonObject result;
	result["capture_id"] = id;
	result["samples"] = (double)sample_count(*session);
	result["samplerate"] = session->get_samplerate();
	result["channels"] = channels;
	return result;
}

static bool store(Session &session, DeviceManager &device_manager,
	const QString &path, const QString &format_name,
	std::pair<uint64_t, uint64_t> range, uint64_t decimation,
	CommandError &error)
{
	const shared_ptr<backend::FileFormat> format =
		device_manager.output_format(format_name.toStdString());
	if (!format) {
		QStringList names;
		for (const shared_ptr<backend::FileFormat> &candidate :
			device_manager.file_backend().output_formats())
			names << QString::fromStdString(candidate->name());
		return fail(error, ErrorInvalidRequest,
			Commands::tr("format: \"%1\" is not an output module; allowed are %2.")
				.arg(format_name, names.join(", ")));
	}

	if (session.get_capture_state() != Session::Stopped)
		return fail(error, ErrorExportFailed,
			Commands::tr("The capture is still running."));

	StoreSession store_session(path.toStdString(), format,
		map<string, Glib::VariantBase>(), range, session);
	store_session.set_decimation(decimation);

	if (!store_session.start())
		return fail(error, ErrorExportFailed, store_session.error());

	store_session.wait();

	if (!store_session.error().isEmpty())
		return fail(error, ErrorExportFailed, store_session.error());

	return true;
}

QJsonValue Commands::save_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Write,
		parameters.value("overwrite").toBool(false), path, error))
		return QJsonValue();
	if (!store(*capture->session, device_manager_, path, "srzip", {0, 0}, 1, error))
		return QJsonValue();

	QJsonObject result;
	result["path"] = path;
	return result;
}

QJsonValue Commands::close_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const shared_ptr<Session> session = capture->session;
	session->stop_capture();
	captures_.erase(parameters.value("capture_id").toInt());
	host_.close_session(session);

	return QJsonObject();
}

QJsonValue Commands::export_raw_data(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const double samplerate = capture->session->get_samplerate();
	std::pair<uint64_t, uint64_t> range = {0, 0};

	if (parameters.contains("start_ms") || parameters.contains("end_ms")) {
		const double start = parameters.value("start_ms").toDouble(0);
		const double end = parameters.contains("end_ms") ?
			parameters.value("end_ms").toDouble() :
			(sample_count(*capture->session) / samplerate * 1000);

		if ((start < 0) || (end <= start)) {
			fail(error, ErrorInvalidRequest,
				tr("end_ms: the range must have start_ms of 0 or more and "
					"end_ms greater than start_ms."));
			return QJsonValue();
		}

		range = {(uint64_t)std::llround(start * samplerate / 1000),
			(uint64_t)std::llround(end * samplerate / 1000)};
	}

	const int ratio = parameters.value("downsample_ratio").toInt(1);
	if (ratio < 1) {
		fail(error, ErrorInvalidRequest,
			tr("downsample_ratio: the value must be 1 or more."));
		return QJsonValue();
	}

	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Write,
		parameters.value("overwrite").toBool(false), path, error))
		return QJsonValue();
	if (!store(*capture->session, device_manager_, path,
		parameters.value("format").toString(), range, ratio, error))
		return QJsonValue();

	QJsonObject result;
	result["path"] = path;
	return result;
}

#ifdef ENABLE_DECODE
static GVariant* option_value(const srd_decoder_option *option,
	const QJsonValue &value)
{
	if (g_variant_is_of_type(option->def, G_VARIANT_TYPE_STRING))
		return value.isString() ?
			g_variant_new_string(value.toString().toUtf8().constData()) : nullptr;

	if (g_variant_is_of_type(option->def, G_VARIANT_TYPE_INT64))
		return (value.isDouble() &&
			(std::floor(value.toDouble()) == value.toDouble())) ?
			g_variant_new_int64((gint64)value.toDouble()) : nullptr;

	if (g_variant_is_of_type(option->def, G_VARIANT_TYPE_DOUBLE))
		return value.isDouble() ? g_variant_new_double(value.toDouble()) : nullptr;

	return nullptr;
}
#endif

QJsonValue Commands::add_decoder(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const QString decoder_id = parameters.value("decoder").toString();
	const srd_decoder *const decoder =
		srd_decoder_get_by_id(decoder_id.toUtf8().constData());
	if (!decoder) {
		fail(error, ErrorInvalidRequest,
			tr("decoder: \"%1\" is not an installed decoder.").arg(decoder_id));
		return QJsonValue();
	}

	const QJsonObject options = parameters.value("options").toObject();
	QStringList option_ids;
	for (const GSList *l = decoder->options; l; l = l->next)
		option_ids << ((const srd_decoder_option*)l->data)->id;

	map<QString, GVariant*> option_values;
	const auto discard_options = [&]() {
		for (auto &entry : option_values)
			g_variant_unref(entry.second);
	};

	for (const QString &key : options.keys()) {
		const srd_decoder_option *option = nullptr;
		for (const GSList *l = decoder->options; l; l = l->next)
			if (key == ((const srd_decoder_option*)l->data)->id)
				option = (const srd_decoder_option*)l->data;

		if (!option) {
			discard_options();
			fail(error, ErrorInvalidRequest, option_ids.isEmpty() ?
				tr("options: the decoder has no option %1; it has none.").arg(key) :
				tr("options: the decoder has no option %1; its options are %2.")
					.arg(key, option_ids.join(", ")));
			return QJsonValue();
		}

		GVariant *const value = option_value(option, options.value(key));
		bool allowed = (value != nullptr);
		QStringList allowed_values;
		if (value && option->values) {
			g_variant_ref_sink(value);
			allowed = false;
			for (const GSList *l = option->values; l; l = l->next) {
				gchar *const text = g_variant_print((GVariant*)l->data, FALSE);
				allowed_values << text;
				g_free(text);
				if (g_variant_equal(value, (GVariant*)l->data))
					allowed = true;
			}
		} else if (value)
			g_variant_ref_sink(value);

		if (!allowed) {
			if (value)
				g_variant_unref(value);
			discard_options();
			fail(error, ErrorInvalidRequest, allowed_values.isEmpty() ?
				tr("options: the value for %1 has the wrong type.").arg(key) :
				tr("options: the value for %1 is not allowed; allowed are %2.")
					.arg(key, allowed_values.join(", ")));
			return QJsonValue();
		}

		option_values[key] = value;
	}

	const QJsonObject channels = parameters.value("channels").toObject();
	QStringList channel_ids;
	for (const GSList *l = decoder->channels; l; l = l->next)
		channel_ids << ((const srd_channel*)l->data)->id;
	for (const GSList *l = decoder->opt_channels; l; l = l->next)
		channel_ids << ((const srd_channel*)l->data)->id;

	map<QString, shared_ptr<data::SignalBase>> assignments;
	for (const QString &key : channels.keys()) {
		if (!channel_ids.contains(key)) {
			discard_options();
			fail(error, ErrorInvalidRequest,
				tr("channels: the decoder has no channel %1; its channels "
					"are %2.").arg(key, channel_ids.join(", ")));
			return QJsonValue();
		}

		QStringList signal_names;
		shared_ptr<data::SignalBase> signal;
		for (const shared_ptr<data::SignalBase> &base :
			capture->session->signalbases()) {
			if (base->type() != data::SignalBase::LogicChannel)
				continue;
			signal_names << base->name();
			if (base->name() == channels.value(key).toString())
				signal = base;
		}

		if (!signal) {
			discard_options();
			fail(error, ErrorInvalidRequest,
				tr("channels: there is no logic signal \"%1\"; the signals "
					"are %2.").arg(channels.value(key).toString(),
					signal_names.join(", ")));
			return QJsonValue();
		}

		assignments[key] = signal;
	}

	shared_ptr<data::DecodeSignal> signal;
	int id = 0;

	if (parameters.contains("stack_on")) {
		const auto entry =
			capture->decoders.find(parameters.value("stack_on").toInt());
		if (entry == capture->decoders.end()) {
			discard_options();
			fail(error, ErrorInvalidRequest,
				tr("stack_on: there is no decoder %1 in this capture.")
					.arg(parameters.value("stack_on").toInt()));
			return QJsonValue();
		}
		signal = entry->second;
		id = entry->first;
		signal->stack_decoder(decoder, false);
	} else {
		signal = capture->session->add_decode_signal();
		if (!signal) {
			discard_options();
			fail(error, ErrorDevice, tr("The decoder could not be added."));
			return QJsonValue();
		}
		signal->stack_decoder(decoder, false);
		id = next_decoder_id_++;
		capture->decoders[id] = signal;
	}

	const shared_ptr<data::decode::Decoder> instance = signal->decoder_stack().back();
	for (auto &entry : option_values)
		instance->set_option(entry.first.toUtf8().constData(), entry.second);

	for (const data::decode::DecodeChannel &channel : signal->get_channels()) {
		if (channel.decoder_ != instance)
			continue;
		const auto assignment = assignments.find(channel.pdch_->id);
		if (assignment != assignments.end())
			signal->assign_signal(channel.id, assignment->second);
	}

	signal->begin_decode();

	QJsonObject result;
	result["decoder_id"] = id;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

QJsonValue Commands::remove_decoder(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const int id = parameters.value("decoder_id").toInt();
	const auto entry = capture->decoders.find(id);
	if (entry == capture->decoders.end()) {
		fail(error, ErrorInvalidRequest,
			tr("decoder_id: there is no decoder %1 in this capture.").arg(id));
		return QJsonValue();
	}

	capture->session->remove_decode_signal(entry->second);
	capture->decoders.erase(entry);

	return QJsonObject();
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

QJsonValue Commands::export_decoder_table(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const int id = parameters.value("decoder_id").toInt();
	const auto entry = capture->decoders.find(id);
	if (entry == capture->decoders.end()) {
		fail(error, ErrorInvalidRequest,
			tr("decoder_id: there is no decoder %1 in this capture.").arg(id));
		return QJsonValue();
	}

	const shared_ptr<data::DecodeSignal> signal = entry->second;
	const Session &session = *capture->session;
	const uint64_t total = sample_count(session);

	const bool decoded = wait_until([&]() {
		return !signal->get_error_message().isEmpty() ||
			(signal->get_decoded_sample_count(0, false) >= (int64_t)total);
	}, DecodeWaitTimeout);

	if (!signal->get_error_message().isEmpty() || !decoded) {
		fail(error, ErrorExportFailed, decoded ?
			tr("The decoder reported: %1").arg(signal->get_error_message()) :
			tr("The decoder did not finish in time."));
		return QJsonValue();
	}

	QStringList columns;
	for (const QJsonValue column : parameters.value("columns").toArray())
		columns << column.toString();
	if (columns.isEmpty())
		columns = TableColumns;

	const QString filter = parameters.value("filter").toString();
	const bool iso = parameters.value("iso_timestamps").toBool(false);
	const double samplerate = session.get_samplerate();
	const qint64 start_time = session.acquisition_start_microseconds();

	std::deque<const data::decode::Annotation*> annotations;
	signal->get_annotation_subset(annotations, 0, 0,
		std::numeric_limits<int64_t>::max());
	std::stable_sort(annotations.begin(), annotations.end(),
		[](const data::decode::Annotation *a, const data::decode::Annotation *b) {
			return a->start_sample() < b->start_sample();
		});

	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Write,
		parameters.value("overwrite").toBool(false), path, error))
		return QJsonValue();
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		fail(error, ErrorExportFailed,
			tr("path: the file %1 could not be written.").arg(path));
		return QJsonValue();
	}

	QTextStream out(&file);
	const auto write_row = [&](const QStringList &cells) {
		QStringList quoted;
		for (QString cell : cells)
			quoted << '"' + cell.replace("\"", "\"\"") + '"';
		out << quoted.join(",") << "\r\n";
	};

	write_row(columns);

	int rows = 0;
	for (const data::decode::Annotation *annotation : annotations) {
		const map<QString, QString> values = {
			{"sample", QString::number(annotation->start_sample())},
			{"time", iso ?
				pv::util::format_iso8601(start_time,
					pv::util::Timestamp(annotation->start_sample()) / samplerate) :
				QString::number(annotation->start_sample() / samplerate, 'g', 12)},
			{"decoder", annotation->row()->decoder()->name()},
			{"row", annotation->row()->description()},
			{"class", annotation->ann_class_description()},
			{"value", annotation->longest_annotation()}};

		if (!filter.isEmpty()) {
			bool matches = false;
			for (const char *const key : {"decoder", "row", "class", "value"})
				matches = matches ||
					values.at(key).contains(filter, Qt::CaseInsensitive);
			if (!matches)
				continue;
		}

		QStringList cells;
		for (const QString &column : columns)
			cells << values.at(column);
		write_row(cells);
		rows++;
	}

	out.flush();
	if (out.status() != QTextStream::Ok) {
		fail(error, ErrorExportFailed,
			tr("path: the file %1 could not be written.").arg(path));
		return QJsonValue();
	}

	QJsonObject result;
	result["path"] = path;
	result["rows"] = rows;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

} // namespace automation
} // namespace pv
