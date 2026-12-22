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
#include <fstream>
#include <numeric>
#include <set>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSettings>
#include <QTextStream>
#include <QUuid>
#include <QThread>

#include <buildversion.h>
#include <config.h>

#include <pv/devicemanager.hpp>
#include <pv/logging.hpp>
#include <pv/session.hpp>
#include <pv/storesession.hpp>
#include <pv/util.hpp>
#include <pv/backend/backend.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/backend/trigger.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/analogmeasure.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/data/segment.hpp>
#include <pv/data/signaldata.hpp>

#include "tokenstore.hpp"
#include "usbcheck.hpp"

#include <pv/data/logic.hpp>
#include <pv/data/logicanalysis.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/protocoldetect.hpp>
#include <pv/data/terminaltext.hpp>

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

const char *const InterfaceVersion = "2.16.0";

const char *const ErrorInvalidRequest = "invalid_request";
const char *const ErrorDeviceMissing = "device_missing";
const char *const ErrorDevice = "device_error";
const char *const ErrorOutOfMemory = "out_of_memory";
const char *const ErrorLoadFailed = "load_failed";
const char *const ErrorExportFailed = "export_failed";
const char *const ErrorDecoder = "decoder_error";
const char *const ErrorForbidden = "forbidden";

static const int DefaultWaitTimeout = 30000;
static const int TimedWaitMargin = 5000;
static const int DecodeWaitTimeout = 120000;
// The buffer of a manual capture started without buffer_mb.
static const int ManualBufferMb = 1000;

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

/// The device's sample rate setting; the rate of the captured data when the
/// device has none (files). Session::get_samplerate() alone gives 1 before
/// the first data arrives.
static double configured_samplerate(const Session &session)
{
	const shared_ptr<Device> device = session.device();
	if (device && device->config_can_get(ConfigId::Samplerate)) {
		const double samplerate = device->read_config(ConfigId::Samplerate);
		if (samplerate > 0)
			return samplerate;
	}

	return session.get_samplerate();
}

/// The setup file written next to a session file, as StoreSession names it.
static QString setup_path_of(const QString &path)
{
	QString setup = path;
	setup.truncate(setup.lastIndexOf('.') > setup.lastIndexOf('/') ?
		setup.lastIndexOf('.') : setup.size());
	return setup + ".pvs";
}

/// A channel of the capture itself, as the channels lists report them:
/// decoder and math traces are signals of the session but not channels.
static bool is_capture_channel(const data::SignalBase &base)
{
	return (base.type() == data::SignalBase::LogicChannel) ||
		(base.type() == data::SignalBase::AnalogChannel);
}

const vector<Command>& Commands::commands()
{
	static const Parameter capture_id = {"capture_id", "integer", true,
		"The number returned by start_capture or load_capture.", {}};

	static const vector<Command> list = {
		{"app_info", "Application version and automation interface version.", {}},
		{"list_devices", "Connected devices with identifier, name and driver, "
			"warnings the device libraries gave while scanning (problems, for "
			"example a device that could not be opened for lack of permission) "
			"and, on Linux, USB devices of instrument makers that no driver "
			"supports (unsupported_usb). Devices are found when Risetime "
			"starts; rescan looks again.", {
			{"rescan", "boolean", false, "Scan for devices again first; needs "
				"the capture scope and no capture running. false if not "
				"given.", {}}}},
		{"start_capture", "Open a session on a device and start a capture.", {
			{"device_id", "string", true, "Identifier from list_devices.", {}},
			{"mode", "string", true, "manual: keeps everything from the "
				"start until stop_capture, or until the buffer (buffer_mb, "
				"1000 MB if not given) is full; "
				"timed: runs for duration_ms or sample_count; "
				"triggered: waits for the trigger (a pulse trigger keeps "
				"before_ms + after_ms of samples).",
				{"manual", "timed", "triggered"}},
			{"samplerate", "integer", false, "Sample rate in Hz.", {}},
			{"sample_count", "integer", false, "Number of samples to capture.", {}},
			{"duration_ms", "number", false, "Capture duration in milliseconds.", {}},
			{"channels", "array", false, "Names of the channels to enable; "
				"all others are disabled.", {}},
			{"buffer_mb", "integer", false, "Memory buffer size in megabytes.", {}},
			{"save_path", "string", false, "Save the capture to this sigrok "
				"session file as soon as it ends, also when it is stopped, so "
				"that it survives a restart of Risetime; saved_path or "
				"save_error tells the outcome. If the capture has decoders "
				"then (added during the capture), the view setup with them "
				"is also written to a .pvs file next to it, so that "
				"load_capture brings them back; with_setup changes that.", {}},
			{"with_setup", "boolean", false, "Only with save_path. true: "
				"always write the .pvs setup file next to it, checked before "
				"the capture starts like save_path. false: never write it, "
				"so decoders added during the capture are not saved. If not "
				"given: written only when the capture has decoders when it "
				"ends. saved_setup_path names the file written; setup_error "
				"tells why it was not.", {}},
			{"overwrite", "boolean", false, "Replace the save_path file, and "
				"its .pvs file, if they exist; false if not given.", {}},
			{"glitch_filters", "object", false, "Channel name to minimum "
				"pulse width in seconds.", {}},
			{"trigger", "object", false, "For mode triggered. "
				"{\"type\": \"simple\", \"conditions\": {channel: low|high|rising|"
				"falling|edge}} or {\"type\": \"pulse\", \"channel\": name, "
				"\"polarity\": high|low, \"min_us\": n, \"max_us\": n, "
				"\"before_ms\": n, \"after_ms\": n}. To catch a power-on "
				"on a UART line, use a low pulse longer than ten bit times, "
				"for example min_us 1000 at 115200 Bd.", {}}}},
		{"stop_capture", "Stop a running capture.", {capture_id}},
		{"wait_capture", "Wait until a capture has ended, or with until "
			"triggered until its trigger has fired. Returns finished, "
			"samples, state, end_reason, requested_samples, "
			"progress_percent while it still runs (not while armed), for mode "
			"triggered trigger_state, trigger_time_ms and trigger_note "
			"(as capture_status gives them), and with a "
			"save_path saved_path or save_error; samples as capture_status "
			"describes it. Many clients "
			"cancel tool calls after about 60 s: wait in steps of at most "
			"50000 ms and call capture_status in between.", {capture_id,
			{"timeout_ms", "integer", false, "Longest time to wait. If not "
				"given: the time a timed or triggered capture still needs "
				"plus 5 s, or 30000 for other captures and while a trigger "
				"is armed.", {}},
			{"until", "string", false, "ended (if not given) or, for mode "
				"triggered, triggered: return as soon as trigger_state is no "
				"longer armed (finished is then false while it records), for "
				"example to tell the user that recording has begun.",
				{"ended", "triggered"}}}},
		{"list_captures", "The captures of this run of Risetime, open and "
			"closed, with their state, why they ended, sample rate, samples, "
			"channels, decoders, owner and saved path.", {}},
		{"capture_status", "State of one capture: running, ended or closed; "
			"end_reason (completed, stopped_by_client, stopped_in_window, "
			"closed_in_window, ended_early, device_error, out_of_memory); "
			"decoders, each with its settings, error (what it reported, "
			"null if nothing) and complete (it has decoded every sample of "
			"the ended capture); "
			"samples, requested_samples and progress. For mode triggered: "
			"trigger_state (armed while waiting, then triggered, or "
			"not_triggered if it ended without firing; no progress while "
			"armed) and trigger_time_ms, where the trigger lies in the kept "
			"samples; trigger_note when a pulse trigger fired before "
			"before_ms had been recorded, so less was kept before it. While a pulse trigger is armed, samples is how full "
			"its pre-trigger buffer is (at most requested_samples); when it "
			"fires, samples drops to the samples kept, and while triggered "
			"counts the samples kept so far; if it ends without firing, "
			"samples is all the buffer holds, which can be more than "
			"requested_samples, since the buffer is sized in whole "
			"megabytes; memory_bytes is the memory held, which includes armed "
			"samples not yet dropped. A closed capture holds none: "
			"memory_bytes 0.", {capture_id}},
		{"list_files", "The files in the token's folder, newest first: "
			"name (relative to the folder, for load_capture), size, "
			"modified time and, for a .sr capture, has_setup (a .pvs next "
			"to it, so load_capture brings back its decoders). Use it to "
			"find earlier captures. Only files directly in the folder; "
			"links and hidden files are left out.", {
			{"pattern", "string", false, "Only names matching this "
				"wildcard pattern, for example *.sr; all files if not "
				"given. An invalid pattern, such as an unclosed [, is "
				"refused.", {}}}},
		{"load_capture", "Open a capture file in a new session. A setup "
			"file next to it (the .pvs that save_capture with_setup "
			"writes) brings back its decoders: they are listed in decoders "
			"(decoder_id, decoder, stack, outputs), ready for "
			"get_decoder_text without add_decoder. It also holds when the "
			"capture was recorded: capture_status gives it as created, "
			"and loaded_at the time it was loaded; without one created is "
			"null.", {
			{"path", "string", true, "File to open.", {}},
			{"samplerate", "integer", false, "Sample rate in Hz, for files "
				"that hold none, such as CSV (read at 1 Hz without it); "
				"refused for files that hold their own.", {}}}},
		{"save_capture", "Save a capture as a sigrok session file. Returns the "
			"files written.", {capture_id,
			{"path", "string", true, "File to write.", {}},
			{"with_setup", "boolean", false, "Also write the view setup to a "
				".pvs file next to it; false if not given.", {}},
			{"overwrite", "boolean", false, "Replace the file if it exists; "
				"false if not given.", {}}}},
		{"close_capture", "Close a session.", {capture_id}},
		{"add_decoder", "Add a protocol decoder to a capture. Returns its "
			"decoder_id, counted per capture from 1 (a removed "
			"decoder's id is not used again), with the capture_id it "
			"belongs to.", {capture_id,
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
				"ISO 8601 UTC timestamps. Refused for a capture loaded from a "
				"file whose recording start is not known (created null).", {}},
			{"overwrite", "boolean", false, "Replace the file if it exists; "
				"false if not given.", {}}}},
		{"get_decoder_rows", "A decoder's annotations, returned in pages: "
			"sample, time (in s from the capture start), decoder, row, "
			"class, value. Works while the capture "
			"runs; complete tells whether everything is decoded.", {capture_id,
			{"decoder_id", "integer", true, "The number returned by add_decoder.", {}},
			{"offset", "integer", false, "First row to return; 0 if not given.", {}},
			{"limit", "integer", false, "Most rows to return; 500 if not given, "
				"at most 5000.", {}},
			{"classes", "array", false, "Only rows of these annotation classes, "
				"by description as list_decoders gives it, for example "
				"\"RX data\"; a class the decoder lacks is refused.", {}},
			{"rows", "array", false, "Only rows of these annotation rows, by "
				"description as list_decoders gives it in annotation_rows, for "
				"example \"RX\"; a row the decoder lacks is refused.", {}},
			{"filter", "string", false, "Only rows containing this text.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}}}},
		{"get_decoder_text", "The bytes a decoder outputs (for uart: rx, tx), "
			"as text in pages, for example a serial console or boot log. "
			"offset and limit count bytes; pages joined give the whole text. "
			"Works while the capture runs. With find, returns instead the "
			"lines that contain it (matches: line number, byte offset of "
			"the line, time in s from the capture start, text), for example to learn when the "
			"kernel started.", {capture_id,
			{"decoder_id", "integer", true, "The number returned by add_decoder.", {}},
			{"output", "string", false, "Output name; if not given, the "
				"first output of the decoder with bytes in the range, else the "
				"first output.", {}},
			{"encoding", "string", false, "ascii if not given. Bytes that "
				"cannot be shown are written as \\xNN; NUL bytes show nothing, "
				"as on a terminal.", {"ascii", "utf-8",
				"latin-1", "hex"}},
			{"escapes", "string", false, "strip (if not given) removes "
				"terminal escape sequences such as colours; keep writes them "
				"with ESC as \\x1B.", {"strip", "keep"}},
			{"offset", "integer", false, "First byte; 0 if not given.", {}},
			{"limit", "integer", false, "Bytes per page; 65536 if not given, "
				"at most 1048576. A page ends a little earlier or later so as "
				"not to split a line that a CR or backspace overwrites, a "
				"character or an escape sequence. With find: the most "
				"matching lines to return; 100 if not given, at most 1000.", {}},
			{"find", "string", false, "Return only the lines containing "
				"this text, ignoring case; offset is then where the search "
				"starts (next_offset continues it). Not for encoding hex.", {}},
			{"regex", "boolean", false, "find is a regular expression "
				"(Perl syntax, case-sensitive unless it starts with (?i)); "
				"false if not given.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}}}},
		{"analyze_channels", "Activity of logic channels in a capture: edges, "
			"idle level, shortest and typical pulse, frequency of periodic "
			"signals, and a guess at UART settings (baud rate, idle level, "
			"glitches left out; lows longer than a frame, such as a board "
			"that is off, do not disturb it). "
			"Call it before adding a uart decoder to find the channel and "
			"rate: uart_guess.add_decoder holds the decoder, channels and "
			"options to pass to add_decoder with the capture_id (the "
			"channel as rx).", {capture_id,
			{"channels", "array", false, "Channel names; all enabled logic "
				"channels if not given.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}}}},
		{"list_decoders", "The installed protocol decoders, with their "
			"channels, options (default and allowed values), annotation "
			"classes, annotation rows (whose descriptions get_decoder_rows's "
			"rows filter takes) and binary outputs: what add_decoder takes.", {
			{"filter", "string", false, "Only decoders whose id or name "
				"contains this text, case ignored; all if not given.", {}}}},
		{"detect_protocols", "Which protocols the logic channels of a capture "
			"carry: UART, I2C, SPI, 1-Wire and CAN are recognised from their "
			"timing, and each candidate is checked by running its decoder where "
			"its channels are busiest. Candidates come best first, with a "
			"confidence from 0 to 1, the evidence, and add_decoder arguments "
			"to pass on as they are (with the capture_id). Call it on a "
			"capture of an unknown bus before adding decoders.", {capture_id,
			{"channels", "array", false, "Channel names; all enabled logic "
				"channels if not given.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}},
			{"verify", "boolean", false, "Check each candidate by decoding "
				"at most 2000000 samples, where its channels have the most "
				"edges; warnings per decoded byte, word, bit or frame lower "
				"the confidence, none raise it. True if not given.", {}}}},
		{"measure", "Timing of logic channels and levels of analog channels "
			"in a capture: per logic channel whether it is periodic, and then "
			"its frequency, period and duty cycle (null otherwise), the share "
			"of time high, high and low pulse widths (count, min, max, mean, "
			"standard deviation), edge counts and glitches; with reference_channel, "
			"the delay from each edge of the reference (or each rising or "
			"falling one, with reference_edge) to the next edge of the "
			"channel (setup, hold, skew). Per analog channel min, max, "
			"peak-to-peak, mean, RMS and frequency. Times are in microseconds.",
			{capture_id,
			{"channels", "array", false, "Channel names; all enabled channels "
				"if not given.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}},
			{"reference_channel", "string", false, "A logic channel to measure "
				"delays from.", {}},
			{"reference_edge", "string", false, "Only with reference_channel: "
				"the edges of the reference to measure from; both if not "
				"given.", {"rising", "falling", "both"}},
			{"min_pulse_ns", "number", false, "Pulses shorter than this count "
				"as glitches; pulses of one sample if not given.", {}}}},
		{"find_pattern", "Where a pattern of logic levels and edges starts in "
			"a capture, for example where a chip select goes low or a reset "
			"line rises: the first matches (sample, and time_ms from the "
			"capture start) and the total.",
			{capture_id,
			{"conditions", "object", true, "Channel name -> low, high, rising, "
				"falling or edge; all must hold at once. A level pattern "
				"matches where it starts to hold.", {}},
			{"start_ms", "number", false, "Start of the time range.", {}},
			{"end_ms", "number", false, "End of the time range.", {}},
			{"limit", "integer", false, "Matches to return; 100 if not "
				"given, at most 10000.", {}}}},
		{"summarize_capture", "A short plain-text summary of a capture, sized "
			"for a model's context: device, rate, length and how it ended, "
			"each active channel (protocol, frequency or activity), each "
			"decoder (annotations per class, warnings, first and last text), "
			"and the protocols detect_protocols found. Also as JSON (data). "
			"Lower sections are shortened first when it is too long; the text "
			"then says what was cut and which tool gives the rest.",
			{capture_id,
			{"max_chars", "integer", false, "Longest text; 4000 if not given, "
				"from 500 to 20000.", {}}}},
		{"show_terminal", "Open or raise the Terminal view of a capture in the "
			"Risetime window, showing a decoder's text output (for example a "
			"UART boot log) to the person at the computer. It opens by itself "
			"when a decoder with text output is added.", {capture_id,
			{"decoder_id", "integer", false, "Decoder to show; the first "
				"decoder with an output if not given.", {}}}},
		{"export_decoder_output", "Write the raw bytes of a decoder output to "
			"a file.", {capture_id,
			{"decoder_id", "integer", true, "The number returned by add_decoder.", {}},
			{"output", "string", false, "Output name; if not given, the "
				"first output with bytes, else the first output.", {}},
			{"path", "string", true, "File to write.", {}},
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
		// get_decoder_text's regex is a switch; the pattern goes in find.
		if ((parameter.name == "regex") && value.isString())
			return fail(error, ErrorInvalidRequest, tr("regex: the value must "
				"be of type boolean; put the pattern in find and set regex "
				"to true."));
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

static const char *const NextCaptureIdKey = "Automation/next_capture_id";
/// Where captures were saved, by capture id, kept between runs.
static const char *const SavedCapturesGroup = "Automation/saved_captures";
/// Saved captures remembered: those within this many ids of the newest.
static const int SavedCapturesKept = 1000;

Commands::Commands(DeviceManager &device_manager, SessionHost &host) :
	device_manager_(device_manager),
	host_(host),
	instance_id_(QUuid::createUuid().toString(QUuid::WithoutBraces)),
	first_capture_id_(std::max(1, QSettings().value(NextCaptureIdKey, 1).toInt())),
	next_capture_id_(first_capture_id_)
{
	host_.watch_closing(this, [this](shared_ptr<Session> session) {
		session_closing(session);
	});

	handlers_["app_info"] = &Commands::app_info;
	handlers_["list_devices"] = &Commands::list_devices;
	handlers_["start_capture"] = &Commands::start_capture;
	handlers_["stop_capture"] = &Commands::stop_capture;
	handlers_["wait_capture"] = &Commands::wait_capture;
	handlers_["list_captures"] = &Commands::list_captures;
	handlers_["capture_status"] = &Commands::capture_status;
	handlers_["list_files"] = &Commands::list_files;
	handlers_["load_capture"] = &Commands::load_capture;
	handlers_["save_capture"] = &Commands::save_capture;
	handlers_["close_capture"] = &Commands::close_capture;
	handlers_["add_decoder"] = &Commands::add_decoder;
	handlers_["remove_decoder"] = &Commands::remove_decoder;
	handlers_["export_raw_data"] = &Commands::export_raw_data;
	handlers_["export_decoder_table"] = &Commands::export_decoder_table;
	handlers_["get_decoder_rows"] = &Commands::get_decoder_rows;
	handlers_["get_decoder_text"] = &Commands::get_decoder_text;
	handlers_["export_decoder_output"] = &Commands::export_decoder_output;
	handlers_["show_terminal"] = &Commands::show_terminal;
	handlers_["analyze_channels"] = &Commands::analyze_channels;
	handlers_["list_decoders"] = &Commands::list_decoders;
	handlers_["detect_protocols"] = &Commands::detect_protocols;
	handlers_["measure"] = &Commands::measure;
	handlers_["find_pattern"] = &Commands::find_pattern;
	handlers_["summarize_capture"] = &Commands::summarize_capture;
}

Commands::~Commands()
{
	for (auto &entry : captures_)
		if (entry.second.session) {
			log_if_lost(entry.first, entry.second, tr("Risetime closed"));
			entry.second.session->stop_capture();
		}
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
		{"list_captures", ScopeRead},
		{"capture_status", ScopeRead},
		{"start_capture", ScopeCapture},
		{"stop_capture", ScopeCapture},
		{"close_capture", ScopeCapture},
		{"add_decoder", ScopeCapture},
		{"remove_decoder", ScopeCapture},
		{"list_files", ScopeFiles},
		{"load_capture", ScopeFiles},
		{"save_capture", ScopeFiles},
		{"export_raw_data", ScopeFiles},
		{"export_decoder_table", ScopeFiles},
		{"get_decoder_rows", ScopeRead},
		{"get_decoder_text", ScopeRead},
		{"show_terminal", ScopeRead},
		{"analyze_channels", ScopeRead},
		{"list_decoders", ScopeRead},
		{"detect_protocols", ScopeRead},
		{"measure", ScopeRead},
		{"find_pattern", ScopeRead},
		{"summarize_capture", ScopeRead},
		{"export_decoder_output", ScopeFiles}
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
	} catch (const QString &e) {
		// Parts of the session and the sigrok backend throw QString; an
		// uncaught one would end the program.
		fail(error, ErrorDevice, e);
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
	// The file system would end the name at a NUL.
	if (path.contains(QChar(0)))
		return fail(error, ErrorInvalidRequest,
			tr("path: the path contains a NUL character."));

	QString absolute = path;
	QString folder;

	if (caller_.restricted) {
		folder = QFileInfo(caller_.folder).canonicalFilePath();
		if (caller_.folder.isEmpty() || folder.isEmpty())
			return fail(error, ErrorForbidden, tr("path: the folder of the token "
				"\"%1\" (%2) does not exist.").arg(caller_.name, caller_.folder));
		absolute = QDir(folder).absoluteFilePath(path);

		// A path that leads out of the folder as written is refused
		// before anything is looked up, so that the answer does not tell
		// whether a file or folder outside exists. Links are checked on
		// the resolved path below.
		const QString cleaned = QDir::cleanPath(absolute);
		if (!inside(cleaned, folder) && !inside(cleaned,
			QDir::cleanPath(QDir(caller_.folder).absolutePath())))
			return fail(error, ErrorForbidden, tr("path: %1 is outside the "
				"folder %2 of the token \"%3\".").arg(path, folder, caller_.name));

		// list_files does not show hidden files, so a client could not see
		// or find one it wrote.
		const QString name = QFileInfo(cleaned).fileName();
		if ((use == PathUse::Write) && name.startsWith('.'))
			return fail(error, ErrorInvalidRequest, tr("path: %1 would be a "
				"hidden file, which list_files does not show; give a name that "
				"does not start with \".\".").arg(name));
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

const int Commands::ProgressInterval = 250;

Commands::ProgressReporter Commands::set_progress_reporter(
	const ProgressReporter &reporter)
{
	const ProgressReporter previous = progress_reporter_;
	progress_reporter_ = reporter;
	return previous;
}

bool Commands::wait_until(const std::function<bool ()> &condition,
	int timeout_ms, const std::function<Progress ()> &progress) const
{
	QElapsedTimer timer, reported;
	timer.start();
	reported.start();

	while (!condition()) {
		if (timer.elapsed() > timeout_ms)
			return false;

		// The reporter is read each time: requests handled meanwhile set
		// and restore their own.
		if (progress_reporter_ && (reported.elapsed() >= ProgressInterval)) {
			reported.restart();
			progress_reporter_(progress ? progress() : Progress());
		}

		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		QThread::msleep(2);
	}

	return true;
}

QJsonObject Commands::state_event(int id) const
{
	QJsonObject event;
	event["capture_id"] = id;
	const auto entry = captures_.find(id);
	if (entry == captures_.end())
		return event;
	const Capture &capture = entry->second;
	event["state"] = state(capture);
	if (state(capture) == "ended")
		event["end_reason"] = end_reason(capture);
	if (capture.session)
		event["samples"] = (double)sample_count(*capture.session);
	QString trigger_state;
	double trigger_ms = -1;
	uint64_t expected = 0, done = 0;
	if (trigger_progress(capture, trigger_state, trigger_ms, expected, done))
		event["trigger_state"] = trigger_state;
	return event;
}

#ifdef ENABLE_DECODE
/// The bytes of a decoder's first binary output so far, without copying
/// them; -1 when it has none.
static double first_output_bytes(data::DecodeSignal &signal)
{
	for (const shared_ptr<data::decode::Decoder> &decoder : signal.decoder_stack()) {
		if (decoder->get_binary_class_count() == 0)
			continue;
		const data::DecodeBinaryClass *const binary_class =
			signal.get_binary_data_class(0, decoder.get(), 0);
		if (!binary_class)
			return 0;
		const uint32_t count = signal.get_binary_data_chunk_count(0,
			decoder.get(), 0);
		double bytes = 0;
		for (uint32_t i = 0; i < count; i++)
			bytes += binary_class->chunks[i].data.size();
		return bytes;
	}
	return -1;
}
#endif

void Commands::watch_decoder(const shared_ptr<data::DecodeSignal> &signal)
{
#ifdef ENABLE_DECODE
	struct Throttle
	{
		QElapsedTimer last;
		bool pending = false;
		QJsonObject sent;  ///< The last event's data, to send no repeats
	};
	const shared_ptr<Throttle> throttle = std::make_shared<Throttle>();
	const data::DecodeSignal *const watched = signal.get();

	const auto send = [this, throttle, watched]() {
		throttle->pending = false;
		throttle->last.restart();
		for (const auto &capture : captures_)
			for (const auto &decoder : capture.second.decoders)
				if (decoder.second.get() == watched) {
					QJsonObject event;
					event["capture_id"] = capture.first;
					event["decoder_id"] = decoder.first;
					const int64_t decoded =
						decoder.second->get_decoded_sample_count(0, false);
					event["decoded_samples"] = (double)decoded;
					// Done when the capture has ended and every sample is
					// decoded, as wait_for_decoder decides.
					event["complete"] = capture_finished(capture.second) &&
						(decoded >= (int64_t)sample_count(*capture.second.session));
					const double bytes = first_output_bytes(*decoder.second);
					event["text_bytes"] = (bytes < 0) ? QJsonValue() :
						QJsonValue(bytes);
					// The decoder thread reports it is done each time it
					// wakes up with no new input; say it once.
					if (event == throttle->sent)
						return;
					throttle->sent = event;
					Q_EMIT automation_event("decoder_output", event);
					return;
				}
	};

	connect(signal.get(), &data::DecodeSignal::new_annotations, this,
		[this, throttle, send]() {
			if (throttle->pending)
				return;
			throttle->pending = true;
			const qint64 since = throttle->last.isValid() ?
				throttle->last.elapsed() : 250;
			QTimer::singleShot(std::max<qint64>(0, 250 - since), this, send);
		});
	// One more when decoding is done, so that a follower learns it.
	connect(signal.get(), &data::DecodeSignal::decode_finished, this,
		[throttle, send]() {
			if (!throttle->pending)
				send();
		});
#else
	(void)signal;
#endif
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
	CommandError &error, bool allow_closed)
{
	const int id = parameters.value("capture_id").toInt();
	const auto entry = captures_.find(id);

	if ((entry != captures_.end()) && (entry->second.session || allow_closed))
		return &entry->second;

	if (entry != captures_.end()) {
		fail(error, ErrorInvalidRequest, tr("capture_id: capture %1 was closed "
			"%2 at %3.").arg(id).arg(entry->second.summary.value("closed_by")
				.toString() == "window" ? tr("in the window") : tr("by a client"))
			.arg(entry->second.closed_at.toString(Qt::ISODateWithMs)));
		return nullptr;
	}

	if ((id > 0) && (id < first_capture_id_)) {
		QString message = tr("capture_id: capture %1 belongs to an earlier run "
			"of Risetime; this run's captures start at %2.")
			.arg(id).arg(first_capture_id_);

		// Where it was saved, if the file is still there and the caller
		// may read it.
		const QString saved = QSettings().value(QString("%1/%2")
			.arg(SavedCapturesGroup).arg(id)).toString();
		QString resolved;
		CommandError unused;
		if (!saved.isEmpty() && QFileInfo::exists(saved) &&
			resolve_path(saved, PathUse::Read, false, resolved, unused))
			message += tr(" It was saved as %1; open it with load_capture.")
				.arg(resolved);
		else
			message += tr(" No saved file of it is known: it was not saved, or "
				"its file is gone or outside the token's folder.");

		fail(error, ErrorInvalidRequest, message);
		return nullptr;
	}

	QStringList open;
	for (const auto &capture : captures_)
		if (capture.second.session)
			open << QString::number(capture.first);
	fail(error, ErrorInvalidRequest, open.isEmpty() ?
		tr("capture_id: there is no capture %1; no capture is open.").arg(id) :
		tr("capture_id: there is no capture %1; open captures are %2.").arg(id)
			.arg(open.join(", ")));
	return nullptr;
}

int Commands::register_capture(const shared_ptr<Session> &session,
	const QString &mode)
{
	Capture capture;
	capture.session = session;
	capture.mutex = std::make_shared<std::mutex>();
	capture.error = std::make_shared<QString>();
	capture.end = std::make_shared<EndFacts>();
	capture.mode = mode;
	capture.owner = caller_.name;
	capture.created = QDateTime::currentDateTimeUtc();

	const int id = next_capture_id_++;
	const shared_ptr<EndFacts> end = capture.end;
	const std::weak_ptr<Session> weak_session = session;
	connect(session.get(), &Session::capture_state_changed, this,
		[this, id, end, weak_session](int state) {
			if (state != Session::Stopped) {
				Q_EMIT automation_event("capture_state", state_event(id));
				return;
			}
			const shared_ptr<Session> stopped = weak_session.lock();
			end->ended = true;
			end->ended_at = QDateTime::currentDateTimeUtc();
			if (stopped) {
				end->window_stop = stopped->stop_was_requested();
				end->samples = sample_count(*stopped);
				const Session::SoftwareTrigger soft = stopped->software_trigger();
				if (soft.fired)
					end->kept_by_trigger = std::min(soft.sample, soft.before) +
						soft.after;
			}
			save_on_end(id);
			Q_EMIT automation_event("capture_state", state_event(id));
		});
	connect(session.get(), &Session::trigger_event, this,
		[this, id](int, util::Timestamp) {
			Q_EMIT automation_event("capture_state", state_event(id));
		});

	QSettings().setValue(NextCaptureIdKey, next_capture_id_);
	captures_[id] = capture;

	if (caller_.restricted)
		session->set_automation_owner(caller_.name);

	QJsonObject event;
	event["capture_id"] = id;
	event["mode"] = mode;
	event["owner"] = capture.owner;
	Q_EMIT automation_event("capture_started", event);

	return id;
}

void Commands::run_capture(Capture &capture)
{
	*capture.end = EndFacts();
	capture.log_mark = logging.device_problems().size();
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

QString Commands::capture_error_with_log(const Capture &capture) const
{
	const QString message = capture_error(capture);
	const QStringList logged = logging.device_problems().mid(capture.log_mark);
	if (message.isEmpty() || logged.isEmpty())
		return message;
	return tr("%1 (device library: %2)").arg(message, logged.join("; "));
}

bool Commands::capture_finished(const Capture &capture) const
{
	return capture.end->ended || !capture_error(capture).isEmpty();
}

QString Commands::end_reason(const Capture &capture) const
{
	const QString message = capture_error(capture);
	if (!message.isEmpty())
		return message.contains("memory", Qt::CaseInsensitive) ?
			"out_of_memory" : "device_error";

	const EndFacts &end = *capture.end;
	if (end.closed_in_window)
		return "closed_in_window";
	if (!end.ended)
		return "none";
	if (end.client_stop)
		return "stopped_by_client";
	if (end.window_stop)
		return "stopped_in_window";
	const uint64_t expected = end.kept_by_trigger ? end.kept_by_trigger :
		capture.requested_samples;
	if ((expected > 0) && (end.samples < expected))
		return "ended_early";
	return "completed";
}

/**
 * A note for a pulse trigger that fired before before_ms had been recorded:
 * it keeps less before the trigger than was asked for. Empty otherwise.
 */
static QString trigger_note(Session &session, double trigger_ms)
{
	const TriggerSetup &setup = session.trigger_setup();
	const double samplerate = session.get_samplerate();
	if ((trigger_ms < 0) || (setup.kind != TriggerSetupPulse) || (samplerate <= 0) ||
		(trigger_ms >= setup.software_before_ms - 500.0 / samplerate))
		return QString();
	return QString("The trigger fired %1 ms after the capture started, so "
		"%1 ms were kept before it, not before_ms %2.")
		.arg(QString::number(trigger_ms, 'g', 4))
		.arg(setup.software_before_ms);
}

bool Commands::trigger_progress(const Capture &capture, QString &trigger_state,
	double &trigger_ms, uint64_t &expected, uint64_t &done) const
{
	if ((capture.mode != "triggered") || !capture.session)
		return false;

	const Session &session = *capture.session;
	const bool finished = capture_finished(capture);
	const double samplerate = configured_samplerate(session);
	const uint64_t samples = sample_count(session);
	expected = capture.requested_samples;
	done = samples;
	trigger_ms = -1;

	if (capture.software_trigger) {
		// The session records continuously, keeps the samples around the
		// trigger and drops the rest when the capture ends.
		const Session::SoftwareTrigger soft = session.software_trigger();
		if (!soft.fired) {
			trigger_state = finished ? "not_triggered" : "armed";
			done = 0;
			return true;
		}
		const uint64_t kept_before = std::min(soft.sample, soft.before);
		trigger_state = "triggered";
		expected = kept_before + soft.after;
		if (!finished)
			done = std::min(expected, kept_before +
				((samples > soft.sample) ? samples - soft.sample : 0));
		if (samplerate > 0)
			trigger_ms = kept_before / samplerate * 1000;
		return true;
	}

	// A device trigger: the device sends no samples before it fires.
	const vector<util::Timestamp> triggers = session.get_triggers(0);
	if (!finished && (session.get_capture_state() == Session::AwaitingTrigger))
		trigger_state = "armed";
	else if (!triggers.empty() || (samples > 0))
		trigger_state = "triggered";
	else
		trigger_state = "not_triggered";
	if (!triggers.empty())
		trigger_ms = triggers.front().convert_to<double>() * 1000;
	return true;
}

QString Commands::state(const Capture &capture) const
{
	if (!capture.session)
		return "closed";
	return capture_finished(capture) ? "ended" : "running";
}

uint64_t Commands::memory_bytes(const Session &session)
{
	std::set<const data::SignalData*> counted;
	uint64_t bytes = 0;

	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		const shared_ptr<data::SignalData> data = base->data();
		if (!data || !counted.insert(data.get()).second)
			continue;
		// A capture into a ring buffer (loop mode, software triggers) has
		// dropped the samples before first_sample().
		for (const shared_ptr<data::Segment> &segment : data->segments())
			bytes += (segment->get_sample_count() - segment->first_sample()) *
				segment->unit_size();
	}

	return bytes;
}

uint64_t Commands::held_samples(const Session &session)
{
	uint64_t count = 0;

	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		const shared_ptr<data::SignalData> data = base->data();
		if (!data)
			continue;
		for (const shared_ptr<data::Segment> &segment : data->segments())
			count = std::max(count,
				segment->get_sample_count() - segment->first_sample());
	}

	return count;
}

QJsonObject Commands::describe(int id, const Capture &capture) const
{
	if (!capture.session) {
		QJsonObject result = capture.summary;
		result["state"] = "closed";
		result["end_reason"] = end_reason(capture);
		result["closed_at"] = capture.closed_at.toString(Qt::ISODateWithMs);
		result.remove("progress_percent");
		// samples stays as a record; the samples themselves are freed.
		result["memory_bytes"] = 0;
		return result;
	}

	const Session &session = *capture.session;
	const uint64_t samples = sample_count(session);

	QJsonArray channels;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases())
		if (base->enabled() && is_capture_channel(*base))
			channels.append(base->name());

	// Each decoder with what it reported and whether it has decoded every
	// sample of an ended capture, so that a failed decoder shows here and
	// not only to those who read its results.
	const bool ended = (state(capture) != "running");
	QJsonArray decoders;
	for (const auto &entry : capture.decoder_settings) {
		QJsonObject decoder = entry.second;
		decoder["decoder_id"] = entry.first;
#ifdef ENABLE_DECODE
		const auto signal = capture.decoders.find(entry.first);
		if (signal != capture.decoders.end()) {
			const QString message = signal->second->get_error_message();
			decoder["error"] = message.isEmpty() ? QJsonValue() : message;
			decoder["complete"] = ended && message.isEmpty() &&
				(signal->second->get_decoded_sample_count(0, false) >=
					(int64_t)samples);
		}
#endif
		decoders.append(decoder);
	}

	QJsonObject result;
	result["capture_id"] = id;
	result["device"] = session.device() ?
		QString::fromStdString(session.device()->full_name()) : QString();
	result["mode"] = capture.mode;
	result["state"] = state(capture);
	result["end_reason"] = end_reason(capture);
	const QString message = capture_error_with_log(capture);
	if (!message.isEmpty())
		result["error"] = message;
	result["samplerate"] = configured_samplerate(session);
	result["samples"] = (double)held_samples(session);
	result["requested_samples"] = capture.requested_samples ?
		QJsonValue((double)capture.requested_samples) : QJsonValue();
	if ((capture.requested_samples > 0) && (state(capture) == "running"))
		result["progress_percent"] = std::min(100.0,
			100.0 * samples / capture.requested_samples);

	QString trigger_state;
	double trigger_ms = -1;
	uint64_t expected = 0, done = 0;
	if (trigger_progress(capture, trigger_state, trigger_ms, expected, done)) {
		result["trigger_state"] = trigger_state;
		result["trigger_time_ms"] = (trigger_ms >= 0) ?
			QJsonValue(trigger_ms) : QJsonValue();
		const QString note = trigger_note(*capture.session, trigger_ms);
		if (!note.isEmpty())
			result["trigger_note"] = note;
		result.remove("progress_percent");
		// The buffer is sized in whole megabytes, so it can hold more than
		// the samples it will keep while it waits.
		if ((trigger_state == "armed") && (capture.requested_samples > 0))
			result["samples"] = (double)std::min(held_samples(session),
				capture.requested_samples);
		if ((trigger_state == "triggered") && (state(capture) == "running")) {
			// The buffer still holds samples from before the window until
			// newer ones push them out; they are dropped at the end.
			result["samples"] = (double)done;
			if (expected > 0)
				result["progress_percent"] =
					std::min(100.0, 100.0 * done / expected);
		}
	}
	result["channels"] = channels;
	result["decoders"] = decoders;
	result["owner"] = capture.owner;
	result["saved_path"] = capture.saved_path.isEmpty() ?
		QJsonValue() : QJsonValue(capture.saved_path);
	if (!capture.save_path.isEmpty())
		result["save_path"] = capture.save_path;
	if (!capture.save_error.isEmpty())
		result["save_error"] = capture.save_error;
	if (!capture.saved_setup_path.isEmpty())
		result["saved_setup_path"] = capture.saved_setup_path;
	if (!capture.setup_error.isEmpty())
		result["setup_error"] = capture.setup_error;
	result["memory_bytes"] = (double)memory_bytes(session);
	if (capture.mode == "file") {
		// When it was recorded, as its setup file tells; null when no
		// setup file holds it.
		result["created"] = session.acquisition_start_known() ?
			QJsonValue(QDateTime::fromMSecsSinceEpoch(
				session.acquisition_start_microseconds() / 1000).toUTC()
				.toString(Qt::ISODateWithMs)) : QJsonValue();
		result["loaded_at"] = capture.created.toString(Qt::ISODateWithMs);
	} else
		result["created"] = capture.created.toString(Qt::ISODateWithMs);
	if (capture.end->ended)
		result["ended_at"] = capture.end->ended_at.toString(Qt::ISODateWithMs);
	return result;
}

void Commands::close_record(int id, Capture &capture, const QString &closed_by)
{
	capture.summary = describe(id, capture);
	capture.summary["closed_by"] = closed_by;
	capture.closed_at = QDateTime::currentDateTimeUtc();
	capture.session->set_automation_owner(QString());
	capture.session.reset();
	capture.decoders.clear();

	QJsonObject event;
	event["capture_id"] = id;
	event["closed_by"] = closed_by;
	Q_EMIT automation_event("capture_closed", event);
}

static bool store(Session &session, DeviceManager &device_manager,
	const QString &path, const QString &format_name,
	std::pair<uint64_t, uint64_t> range, uint64_t decimation,
	CommandError &error, QJsonArray &files, bool with_setup);

void Commands::remember_saved(int id, const QString &path) const
{
	QSettings settings;
	settings.beginGroup(SavedCapturesGroup);
	settings.setValue(QString::number(id), path);
	for (const QString &key : settings.childKeys())
		if (key.toInt() <= id - SavedCapturesKept)
			settings.remove(key);
	settings.endGroup();
}

void Commands::save_on_end(int id)
{
	const auto entry = captures_.find(id);
	if (entry == captures_.end())
		return;
	Capture &capture = entry->second;
	if (!capture.session || capture.save_path.isEmpty() || capture.save_attempted)
		return;
	capture.save_attempted = true;

	CommandError error;
	QJsonArray files;
	if (sample_count(*capture.session) == 0)
		capture.save_error = tr("the capture has no samples to save.");
	else if (!capture.save_overwrite && QFileInfo::exists(capture.save_path))
		capture.save_error = tr("%1 was created while the capture ran; it is "
			"kept, as overwrite was not given.").arg(capture.save_path);
	else {
		// Without with_setup, the setup is written when the capture has
		// decoders, which would be lost without it.
		bool has_decoders = false;
		for (const shared_ptr<data::SignalBase> &base :
			capture.session->signalbases())
			has_decoders = has_decoders ||
				(base->type() == data::SignalBase::DecodeChannel);
		bool with_setup = capture.save_setup_given ? capture.save_setup :
			has_decoders;
		const QString setup = setup_path_of(capture.save_path);
		if (with_setup && !capture.save_overwrite && QFileInfo::exists(setup)) {
			with_setup = false;
			capture.setup_error = tr("%1 exists; it is kept, as overwrite was "
				"not given, and the setup was not written.").arg(setup);
		}

		if (store(*capture.session, device_manager_, capture.save_path,
			"srzip", {0, 0}, 1, error, files, with_setup)) {
			capture.saved_path = capture.save_path;
			if (files.size() > 1)
				capture.saved_setup_path = files[1].toString();
			remember_saved(id, capture.saved_path);
		} else
			capture.save_error = error.message;
	}

	if (!capture.save_error.isEmpty())
		qWarning().noquote() << tr("Automation: capture %1 was not saved to "
			"%2: %3").arg(id).arg(capture.save_path, capture.save_error);
	if (!capture.setup_error.isEmpty())
		qWarning().noquote() << tr("Automation: the setup of capture %1 was "
			"not saved: %2").arg(id).arg(capture.setup_error);
}

void Commands::log_if_lost(int id, const Capture &capture,
	const QString &how) const
{
	if (!capture.session)
		return;
	if (!capture_finished(capture)) {
		QString trigger_state;
		double trigger_ms = -1;
		uint64_t expected = 0, done = 0;
		const bool armed = trigger_progress(capture, trigger_state, trigger_ms,
			expected, done) && (trigger_state == "armed");
		qWarning().noquote() << tr("Automation: capture %1 of %2 was %3 when "
			"%4; it ended there.").arg(id).arg(capture.owner,
			armed ? tr("armed") : tr("running"), how);
	} else if (capture.saved_path.isEmpty() &&
		(sample_count(*capture.session) > 0))
		qWarning().noquote() << tr("Automation: capture %1 of %2 had not been "
			"saved when %3; its %4 samples are lost.").arg(id).arg(capture.owner,
			how).arg(sample_count(*capture.session));
}

void Commands::session_closing(shared_ptr<Session> session)
{
	for (auto &entry : captures_) {
		Capture &capture = entry.second;
		if (capture.session != session)
			continue;

		log_if_lost(entry.first, capture, tr("its tab was closed"));

		if (!capture_finished(capture))
			capture.end->closed_in_window = true;
		close_record(entry.first, capture, "window");
	}
}

QJsonValue Commands::list_captures(const QJsonObject &parameters,
	CommandError &error)
{
	(void)parameters;
	(void)error;

	QJsonArray captures;
	for (const auto &entry : captures_)
		captures.append(describe(entry.first, entry.second));

	QJsonObject result;
	result["captures"] = captures;
	result["instance_id"] = instance_id_;
	return result;
}

QJsonValue Commands::capture_status(const QJsonObject &parameters,
	CommandError &error)
{
	const Capture *const capture = find_capture(parameters, error, true);
	if (!capture)
		return QJsonValue();

	return describe(parameters.value("capture_id").toInt(), *capture);
}

QJsonValue Commands::app_info(const QJsonObject &parameters,
	CommandError &error)
{
	(void)parameters;
	(void)error;

	QJsonObject result;
	result["application"] = PV_TITLE;
	result["application_version"] = PV_BUILD_VERSION_STRING;
	result["interface_version"] = InterfaceVersion;
	result["instance_id"] = instance_id_;
	result["first_capture_id"] = first_capture_id_;
	result["features"] = QJsonObject({{"events", RISETIME_AUTOMATION_EVENTS != 0}});
	return result;
}

QJsonValue Commands::list_devices(const QJsonObject &parameters,
	CommandError &error)
{
	if (parameters.value("rescan").toBool(false)) {
		if (!caller_.has_scope(ScopeCapture)) {
			fail(error, ErrorForbidden, tr("rescan: the token \"%1\" does not "
				"have the scope \"capture\" that a rescan needs.").arg(caller_.name));
			return QJsonValue();
		}

		bool running = host_.any_capturing();
		for (const auto &entry : captures_)
			running = running ||
				(entry.second.session && !capture_finished(entry.second));
		if (running) {
			fail(error, ErrorInvalidRequest, tr("rescan: a capture is running; "
				"devices cannot be scanned again until it ends."));
			return QJsonValue();
		}

		logging.clear_device_problems();
		for (const shared_ptr<backend::Backend> &backend : device_manager_.backends())
			device_manager_.rescan_backend(backend.get());
	}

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

	QJsonArray problems;
	for (const QString &message : logging.device_problems()) {
		const int colon = message.indexOf(": ");
		QJsonObject problem;
		problem["driver"] = (colon > 0) ? message.left(colon) : QString();
		problem["message"] = (colon > 0) ? message.mid(colon + 2) : message;
		problems.append(problem);
	}

	QJsonObject result;
	result["devices"] = devices;
	result["problems"] = problems;
#ifdef __linux__
	bool rules_found = false;
	result["unsupported_usb"] = find_unsupported_usb("/sys/bus/usb/devices",
		default_udev_rule_folders(), rules_found);
	result["usb_rules_found"] = rules_found;
#endif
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
		// Everything from the start until stop_capture, up to buffer_mb;
		// without it, a fixed buffer rather than whatever sample limit an
		// earlier capture left on the device.
		session.set_until_stopped(true);
		if (!parameters.contains("buffer_mb"))
			session.set_memory_limit(ManualBufferMb);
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

		if (!trigger.contains("channel"))
			return fail(error, ErrorInvalidRequest,
				tr("trigger.channel: a pulse trigger needs the channel of the "
					"pulse; the channels are %1.").arg(channel_names.join(", ")));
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

		// max_us 0 means no maximum; any other maximum below the minimum
		// would arm a trigger that can never fire.
		const double min_us = trigger.value("min_us").toDouble(0);
		const double max_us = trigger.value("max_us").toDouble(0);
		if ((max_us > 0) && (min_us > max_us))
			return fail(error, ErrorInvalidRequest,
				tr("trigger.max_us: %1 is less than min_us %2, so no pulse "
					"could match; give a larger max_us, or 0 for no maximum.")
					.arg(max_us).arg(min_us));

		TriggerSetup &setup = session.trigger_setup();
		setup.kind = TriggerSetupPulse;
		setup.pulse_channel = base->logic_bit_index();
		setup.pulse_high = (polarity == "high");
		setup.pulse_min_us = min_us;
		setup.pulse_max_us = max_us;
		setup.pulse_linked.clear();
		setup.software_before_ms = (int)trigger.value("before_ms").toDouble(100);
		setup.software_after_ms = (int)trigger.value("after_ms").toDouble(100);
		capture.software_trigger = true;

		// The samples kept around the trigger, as the session counts them.
		const uint64_t rate = (uint64_t)samplerate;
		capture.requested_samples =
			(uint64_t)setup.software_before_ms * rate / 1000 +
			(uint64_t)setup.software_after_ms * rate / 1000;

		// Without buffer_mb, the session would record into a buffer sized by
		// whatever sample limit an earlier capture left on the device; size
		// it for the samples kept instead, as the session counts bytes.
		if (!parameters.contains("buffer_mb") && (capture.requested_samples > 0)) {
			int logic_bits = 0, analog_channels = 0;
			for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
				if (!base->enabled())
					continue;
				if (base->type() == data::SignalBase::LogicChannel)
					logic_bits = std::max(logic_bits, (int)base->logic_bit_index() + 1);
				else if (base->type() == data::SignalBase::AnalogChannel)
					analog_channels++;
			}
			const uint64_t bytes_per_sample = std::max<uint64_t>(1,
				(uint64_t)(logic_bits + 7) / 8 + analog_channels * sizeof(float));
			const uint64_t megabytes =
				(capture.requested_samples * bytes_per_sample + 999999) / 1000000;
			if (megabytes > 65536)
				return fail(error, ErrorInvalidRequest,
					tr("trigger: before_ms and after_ms need %1 MB at this sample "
						"rate, more than the 65536 MB allowed.").arg(megabytes));
			session.set_memory_limit((int)megabytes);
		}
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
	capture.requested_samples = limit;

	if (mode == "triggered") {
		for (const QString &key : trigger.keys())
			if ((key != "type") && (key != "conditions")) {
				QString message = tr("trigger: unknown entry %1; allowed are "
					"type, conditions.").arg(key);
				if ((key == "before_ms") || (key == "after_ms"))
					message += tr(" A simple trigger records from the trigger "
						"on; to keep samples before it, use a pulse trigger.");
				return fail(error, ErrorInvalidRequest, message);
			}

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

/// MemAvailable from /proc/meminfo, in bytes; 0 where it is not known.
static uint64_t available_memory()
{
	std::ifstream meminfo("/proc/meminfo");
	std::string key;
	uint64_t value = 0;
	std::string unit;

	while (meminfo >> key >> value >> unit)
		if (key == "MemAvailable:")
			return value * 1024;

	return 0;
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

	// A device that is capturing for another session is refused before it
	// is touched: opening, closing or attaching it below would pull it from
	// under that capture while its acquisition thread still writes data.
	for (const shared_ptr<Session> &other : host_.all_sessions()) {
		if (!other->device() ||
			(other->device()->full_name() != device->full_name()) ||
			(other->get_capture_state() == Session::Stopped))
			continue;

		QString holder = tr("the session \"%1\" in the Risetime window")
			.arg(other->name());
		for (const auto &entry : captures_)
			if (entry.second.session == other)
				holder = tr("capture %1").arg(entry.first);
		fail(error, ErrorDevice, tr("device_id: the device %1 is in use by %2, "
			"which is still capturing; wait for it to end or stop it, then "
			"try again.").arg(QString::fromStdString(device->full_name()),
			holder));
		return QJsonValue();
	}

	// The file to save to is checked before anything starts.
	const bool save_overwrite = parameters.value("overwrite").toBool(false);
	QString save_path;
	if (parameters.contains("save_path") && !resolve_path(
		parameters.value("save_path").toString(), PathUse::Write,
		save_overwrite, save_path, error)) {
		// The message names the parameter as path.
		if (error.message.startsWith("path:"))
			error.message.replace(0, 5, "save_path:");
		return QJsonValue();
	}
	const bool save_setup_given = parameters.contains("with_setup");
	const bool save_setup = parameters.value("with_setup").toBool(false);
	if (save_setup_given && save_path.isEmpty()) {
		fail(error, ErrorInvalidRequest, tr("with_setup: only allowed with "
			"save_path."));
		return QJsonValue();
	}
	if (save_setup) {
		QString resolved_setup;
		if (!resolve_path(setup_path_of(save_path), PathUse::Write,
			save_overwrite, resolved_setup, error)) {
			if (error.message.startsWith("path:"))
				error.message.replace(0, 5, "with_setup:");
			return QJsonValue();
		}
	}

	const int problems_before = logging.device_problems().size();
	const auto with_log = [&](const QString &reason) {
		QString message = reason;
		const QStringList logged = logging.device_problems().mid(problems_before);
		if (!logged.isEmpty())
			message = tr("%1 (device library: %2)").arg(message, logged.join("; "));

		// Most devices can be open in one session only; a session of the
		// user's, such as one restored at startup, may hold this one.
		for (const shared_ptr<Session> &other : host_.all_sessions()) {
			bool own = false;
			for (const auto &entry : captures_)
				own = own || (entry.second.session == other);
			if (!own && other->device() &&
				(other->device()->full_name() == device->full_name()))
				message += tr(". The session \"%1\" in the Risetime window has "
					"this device open; close that session or give it another "
					"device, then try again.").arg(other->name());
		}
		return message;
	};

	try {
		device->open();
		device->close();
	} catch (const Error &e) {
		fail(error, ErrorDevice, tr("The device could not be opened: %1")
			.arg(with_log(e.what())));
		return QJsonValue();
	} catch (const QString &e) {
		// HardwareDevice::open() reports libsigrok errors as a QString.
		fail(error, ErrorDevice, tr("The device could not be opened: %1")
			.arg(with_log(e)));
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

	// The arguments are checked on the session before the capture gets an
	// id, so that a refused call uses none up.
	Capture prepared;
	prepared.session = session;

	bool configured = false;
	try {
		configured = configure_capture(prepared, parameters, error);
	} catch (const Error &e) {
		fail(error, ErrorDevice, e.what());
	}

	if (!configured) {
		host_.close_session(session);
		return QJsonValue();
	}

	// Estimated memory: the requested samples of every enabled channel, or
	// the buffer of a capture without a sample limit.
	int logic_channels = 0, analog_channels = 0;
	QJsonArray channels;
	for (const shared_ptr<data::SignalBase> &base : session->signalbases()) {
		if (!base->enabled() || !is_capture_channel(*base))
			continue;
		channels.append(base->name());
		if (base->type() == data::SignalBase::LogicChannel)
			logic_channels++;
		else if (base->type() == data::SignalBase::AnalogChannel)
			analog_channels++;
	}
	const uint64_t bytes_per_sample = ((logic_channels + 7) / 8) +
		analog_channels * sizeof(float);
	// buffer_mb, or the default buffer of a manual capture without it; in
	// MB of 1000000 bytes, as the session sizes the buffer.
	const int buffer_mb = parameters.contains("buffer_mb") ?
		parameters.value("buffer_mb").toInt() :
		((parameters.value("mode").toString() == "manual") ? ManualBufferMb : 0);
	const uint64_t buffer = (uint64_t)buffer_mb * 1000000;
	uint64_t estimate = prepared.requested_samples ?
		prepared.requested_samples * bytes_per_sample : buffer;
	// A software trigger fills its whole buffer while it waits.
	if (prepared.software_trigger)
		estimate = std::max(estimate, buffer);
	const uint64_t available = available_memory();

	if ((available > 0) && (estimate > available)) {
		host_.close_session(session);
		fail(error, ErrorOutOfMemory, tr("The capture needs about %1 MB, but "
			"the system reports only %2 MB available.")
			.arg(estimate / 1000000).arg(available / 1000000));
		return QJsonValue();
	}

	const int id = register_capture(session, parameters.value("mode").toString());
	Capture &capture = captures_[id];
	capture.save_path = save_path;
	capture.save_overwrite = save_overwrite;
	capture.save_setup_given = save_setup_given;
	capture.save_setup = save_setup;
	capture.requested_samples = prepared.requested_samples;
	capture.software_trigger = prepared.software_trigger;

	run_capture(capture);

	// created is when recording began, as the setup file records it, not
	// when this record was made, before the device was opened.
	if (session->acquisition_start_known())
		capture.created = QDateTime::fromMSecsSinceEpoch(
			session->acquisition_start_microseconds() / 1000).toUTC();

	const double samplerate = configured_samplerate(*session);
	QJsonObject result;
	result["capture_id"] = id;
	result["samplerate"] = samplerate;
	result["requested_samples"] = capture.requested_samples ?
		QJsonValue((double)capture.requested_samples) : QJsonValue();
	if (capture.requested_samples && (samplerate > 0))
		result["duration_ms"] = capture.requested_samples / samplerate * 1000;
	result["channels"] = channels;
	if (parameters.contains("buffer_mb"))
		result["buffer_mb"] = parameters.value("buffer_mb");
	result["estimated_memory_bytes"] = (double)estimate;
	if (!save_path.isEmpty())
		result["save_path"] = save_path;
	if (save_setup)
		result["setup_path"] = setup_path_of(save_path);
	return result;
}

QJsonValue Commands::stop_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	// A capture that has already ended keeps the reason it ended for.
	if (!capture_finished(*capture))
		capture->end->client_stop = true;
	capture->session->stop_capture();
	QCoreApplication::processEvents();

	QJsonObject result;
	result["samples"] = (double)held_samples(*capture->session);
	result["state"] = state(*capture);
	result["end_reason"] = end_reason(*capture);
	return result;
}

QJsonValue Commands::wait_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	int timeout = DefaultWaitTimeout;
	const double samplerate = configured_samplerate(*capture->session);
	const uint64_t samples = sample_count(*capture->session);
	QString trigger_state;
	double trigger_ms = -1;
	uint64_t expected = capture->requested_samples, done = samples;
	const bool triggered_mode = trigger_progress(*capture, trigger_state,
		trigger_ms, expected, done);
	const bool until_triggered =
		parameters.value("until").toString("ended") == "triggered";
	if (until_triggered && !triggered_mode) {
		fail(error, ErrorInvalidRequest, tr("until: \"triggered\" needs a "
			"capture in mode triggered; this one is in mode %1.")
			.arg(capture->mode));
		return QJsonValue();
	}
	if (parameters.contains("timeout_ms"))
		timeout = parameters.value("timeout_ms").toInt();
	else if ((triggered_mode && (trigger_state == "armed")) || (samplerate <= 0))
		timeout = DefaultWaitTimeout; // nobody knows when it fires
	else if (expected > done)
		timeout = (int)std::min(2147483647.0,
			(expected - done) / samplerate * 1000 + TimedWaitMargin);
	if (timeout < 0) {
		fail(error, ErrorInvalidRequest,
			tr("timeout_ms: the value must be 0 or more."));
		return QJsonValue();
	}

	const Capture snapshot = *capture;
	const auto progress = [&]() {
		Progress now;
		QString state;
		double unused_ms = -1;
		uint64_t now_expected = snapshot.requested_samples,
			now_done = sample_count(*snapshot.session);
		if (trigger_progress(snapshot, state, unused_ms, now_expected, now_done) &&
			(state == "armed")) {
			now.message = "armed, waiting for the trigger";
			return now; // counted in time
		}
		now.progress = (double)now_done;
		now.total = (double)now_expected;
		now.message = QString("%1 samples").arg(now_done);
		return now;
	};
	const bool finished = wait_until([&]() {
		if (capture_finished(snapshot))
			return true;
		if (!until_triggered)
			return false;
		QString state;
		double unused_ms = -1;
		uint64_t unused_expected = 0, unused_done = 0;
		trigger_progress(snapshot, state, unused_ms, unused_expected,
			unused_done);
		return state != "armed";
	}, timeout, progress) && capture_finished(snapshot);

	const QString message = capture_error(snapshot);
	if (!message.isEmpty()) {
		fail(error, message.contains("memory", Qt::CaseInsensitive) ?
			ErrorOutOfMemory : ErrorDevice, capture_error_with_log(snapshot));
		return QJsonValue();
	}

	QJsonObject result;
	result["finished"] = finished;
	result["samples"] = (double)held_samples(*snapshot.session);
	result["state"] = state(snapshot);
	result["end_reason"] = end_reason(snapshot);
	result["requested_samples"] = snapshot.requested_samples ?
		QJsonValue((double)snapshot.requested_samples) : QJsonValue();
	// Progress of a capture still running, as capture_status gives it.
	const bool running = state(snapshot) == "running";
	if (running && (snapshot.requested_samples > 0))
		result["progress_percent"] = std::min(100.0, 100.0 *
			sample_count(*snapshot.session) / snapshot.requested_samples);
	if (trigger_progress(snapshot, trigger_state, trigger_ms, expected, done)) {
		result["trigger_state"] = trigger_state;
		result["trigger_time_ms"] = (trigger_ms >= 0) ?
			QJsonValue(trigger_ms) : QJsonValue();
		const QString note = trigger_note(*snapshot.session, trigger_ms);
		if (!note.isEmpty())
			result["trigger_note"] = note;
		// No progress while armed; once triggered, the samples kept so far.
		result.remove("progress_percent");
		if ((trigger_state == "armed") && (snapshot.requested_samples > 0))
			result["samples"] = (double)std::min(held_samples(*snapshot.session),
				snapshot.requested_samples);
		if ((trigger_state == "triggered") && running) {
			result["samples"] = (double)done;
			if (expected > 0)
				result["progress_percent"] =
					std::min(100.0, 100.0 * done / expected);
		}
	}
	if (!capture->save_path.isEmpty()) {
		result["saved_path"] = capture->saved_path.isEmpty() ?
			QJsonValue() : QJsonValue(capture->saved_path);
		if (!capture->save_error.isEmpty())
			result["save_error"] = capture->save_error;
		if (!capture->saved_setup_path.isEmpty())
			result["saved_setup_path"] = capture->saved_setup_path;
		if (!capture->setup_error.isEmpty())
			result["setup_error"] = capture->setup_error;
	}
	result["memory_bytes"] = (double)memory_bytes(*snapshot.session);
	return result;
}

QJsonValue Commands::list_files(const QJsonObject &parameters,
	CommandError &error)
{
	// Most files returned; a folder with more says so in truncated.
	const int MaxFiles = 1000;

	if (!caller_.restricted || caller_.folder.isEmpty()) {
		fail(error, ErrorInvalidRequest, tr("list_files lists the folder of a "
			"token; this caller has none."));
		return QJsonValue();
	}
	const QString folder = QFileInfo(caller_.folder).canonicalFilePath();
	if (folder.isEmpty()) {
		fail(error, ErrorForbidden, tr("The folder of the token \"%1\" (%2) "
			"does not exist.").arg(caller_.name, caller_.folder));
		return QJsonValue();
	}

	QStringList filters;
	if (parameters.contains("pattern")) {
		// QDir would only log a pattern it cannot use and list nothing.
		const QString pattern = parameters.value("pattern").toString();
		if (!QRegularExpression(QRegularExpression::wildcardToRegularExpression(
			pattern)).isValid()) {
			fail(error, ErrorInvalidRequest, tr("pattern: \"%1\" is not a valid "
				"wildcard pattern; use * for any characters, ? for one, and "
				"[abc] for one of a set.").arg(pattern));
			return QJsonValue();
		}
		if (pattern.contains('/')) {
			fail(error, ErrorInvalidRequest, tr("pattern: \"%1\" names a "
				"folder; the pattern matches the names of the files in the "
				"token's folder, without \"/\".").arg(pattern));
			return QJsonValue();
		}
		filters << pattern;
	}

	// No links: their size and time would describe files outside it.
	const QFileInfoList entries = QDir(folder).entryInfoList(filters,
		QDir::Files | QDir::NoSymLinks, QDir::Time);

	QJsonArray files;
	for (const QFileInfo &entry : entries) {
		if (files.size() == MaxFiles)
			break;
		QJsonObject file;
		file["name"] = entry.fileName();
		file["size"] = (double)entry.size();
		file["modified"] = entry.lastModified().toUTC()
			.toString(Qt::ISODateWithMs);
		if (entry.suffix().compare("sr", Qt::CaseInsensitive) == 0) {
			const QFileInfo setup(folder + "/" + entry.completeBaseName() + ".pvs");
			file["has_setup"] = setup.isFile() && !setup.isSymLink();
		}
		files.append(file);
	}

	QJsonObject result;
	result["folder"] = folder;
	result["files"] = files;
	result["truncated"] = entries.size() > MaxFiles;
	return result;
}

QJsonValue Commands::load_capture(const QJsonObject &parameters,
	CommandError &error)
{
	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Read,
		false, path, error))
		return QJsonValue();

	const bool rate_given = parameters.contains("samplerate");
	if (rate_given && (parameters.value("samplerate").toDouble() < 1)) {
		fail(error, ErrorInvalidRequest,
			tr("samplerate: the value must be greater than 0."));
		return QJsonValue();
	}

	shared_ptr<Device> device;
	try {
		shared_ptr<backend::FileFormat> format;
		if (&device_manager_.backend_for_file(path.toStdString()) ==
			&device_manager_.file_backend())
			format = device_manager_.file_backend().input_format_match(
				path.toStdString());

		// A sample rate only for input formats that take one (CSV, raw
		// binary); others, and session files, hold their own.
		map<string, Glib::VariantBase> options;
		if (rate_given) {
			bool takes_rate = false;
			if (format)
				for (const backend::FormatOption &option : format->options())
					takes_rate = takes_rate || (option.id == "samplerate");
			if (!takes_rate) {
				fail(error, ErrorInvalidRequest, tr("samplerate: this file "
					"holds its own sample rate; samplerate is only for formats "
					"that hold none, such as CSV."));
				return QJsonValue();
			}
			options = format->parse_options({"samplerate=" + std::to_string(
				(uint64_t)parameters.value("samplerate").toDouble())});
		}

		device = format ?
			device_manager_.file_backend().create_input_file(
				path.toStdString(), format, options) :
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

	// A setup file next to the capture (save_capture with_setup, or the
	// window's Save) brings back its decoders, as when the window opens
	// the file. One that the path rules refuse, such as a link out of the
	// token's folder, is not read.
	QString setup = path;
	setup.truncate(setup.lastIndexOf('.') > setup.lastIndexOf('/') ?
		setup.lastIndexOf('.') : setup.size());
	setup += ".pvs";
	QString setup_path;
	CommandError setup_error;
	if (QFileInfo::exists(setup) && resolve_path(setup, PathUse::Read, false,
		setup_path, setup_error)) {
		QSettings settings(setup_path, QSettings::IniFormat);
		session->restore_setup(settings);
	} else
		setup_path.clear();

	const int id = register_capture(session, "file");
	const Capture capture = captures_[id];
	captures_[id].session->set_name(QFileInfo(path).fileName());

	run_capture(captures_[id]);
	wait_until([&]() { return capture_finished(capture); }, DecodeWaitTimeout,
		[]() { Progress loading; loading.message = "loading"; return loading; });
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

	captures_[id].requested_samples = sample_count(*session);
	captures_[id].saved_path = path;
	remember_saved(id, path);

	QJsonArray channels;
	for (const shared_ptr<data::SignalBase> &base : session->signalbases())
		if (is_capture_channel(*base))
			channels.append(base->name());

	QJsonObject result;
	result["capture_id"] = id;
	result["samples"] = (double)sample_count(*session);
	result["samplerate"] = session->get_samplerate();
	result["channels"] = channels;
	result["setup_path"] = setup_path.isEmpty() ?
		QJsonValue() : QJsonValue(setup_path);
	result["decoders"] = register_restored_decoders(captures_[id]);
	return result;
}

/// Puts a line of column names in a CSV file that libsigrok wrote with
/// label=off, after its leading ";" comment lines. The columns are the
/// device's enabled channels, in its order, as libsigrok writes them.
static bool add_csv_header(Session &session, const QString &path,
	CommandError &error)
{
	QStringList names;
	for (const shared_ptr<backend::Channel> &channel :
		session.device()->channels())
		if (channel->enabled())
			names << QString::fromStdString(channel->name());

	QFile in(path);
	QFile out(path + ".header");
	if (!in.open(QIODevice::ReadOnly) ||
		!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return fail(error, ErrorExportFailed, Commands::tr("The column "
			"names could not be added to %1.").arg(path));

	while (!in.atEnd() && in.peek(1) == ";")
		out.write(in.readLine());
	out.write((names.join(",") + "\n").toUtf8());
	while (!in.atEnd())
		out.write(in.read(1 << 20));

	const bool written = (out.error() == QFileDevice::NoError);
	in.close();
	out.close();
	if (!written || !QFile::remove(path) || !out.rename(path)) {
		QFile::remove(path + ".header");
		return fail(error, ErrorExportFailed, Commands::tr("The column "
			"names could not be added to %1.").arg(path));
	}
	return true;
}

static bool store(Session &session, DeviceManager &device_manager,
	const QString &path, const QString &format_name,
	std::pair<uint64_t, uint64_t> range, uint64_t decimation,
	CommandError &error, QJsonArray &files, bool with_setup = false)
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

	// The CSV module heads its columns with units ("logic") by default; the
	// channel names tell an agent which column is which. They are added
	// afterwards: with label=channel, libsigrok 0.5.2 frees the names of
	// analog channels after writing, and the next export or save of the
	// capture frees them again (a double free).
	map<string, Glib::VariantBase> options;
	if (format_name == "csv")
		options = format->parse_options({"label=off"});

	StoreSession store_session(path.toStdString(), format, options, range,
		session);
	store_session.set_decimation(decimation);
	store_session.set_save_setup(with_setup);

	if (!store_session.start())
		return fail(error, ErrorExportFailed, store_session.error());

	store_session.wait();

	if (!store_session.error().isEmpty())
		return fail(error, ErrorExportFailed, store_session.error());

	if ((format_name == "csv") && !add_csv_header(session, path, error))
		return false;

	files.append(path);
	if (!store_session.setup_file_name().isEmpty())
		files.append(store_session.setup_file_name());
	return true;
}

QJsonValue Commands::save_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const bool overwrite = parameters.value("overwrite").toBool(false);
	const bool with_setup = parameters.value("with_setup").toBool(false);
	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Write,
		overwrite, path, error))
		return QJsonValue();

	if (with_setup) {
		QString setup = path;
		setup.truncate(setup.lastIndexOf('.') > setup.lastIndexOf('/') ?
			setup.lastIndexOf('.') : setup.size());
		QString resolved_setup;
		if (!resolve_path(setup + ".pvs", PathUse::Write, overwrite,
			resolved_setup, error))
			return QJsonValue();
	}

	QJsonArray files;
	if (!store(*capture->session, device_manager_, path, "srzip", {0, 0}, 1,
		error, files, with_setup))
		return QJsonValue();
	capture->saved_path = path;
	remember_saved(parameters.value("capture_id").toInt(), path);

	QJsonObject result;
	result["path"] = path;
	result["files"] = files;
	return result;
}

QJsonValue Commands::close_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const shared_ptr<Session> session = capture->session;
	if (!capture_finished(*capture))
		capture->end->client_stop = true;
	session->stop_capture();
	QCoreApplication::processEvents();
	close_record(parameters.value("capture_id").toInt(), *capture, "client");
	const shared_ptr<Device> device = session->device();
	host_.close_session(session);

	// A device stays open when its session closes, as in PulseView. Close
	// it unless a session of the window or a running capture uses it, so
	// that other programs can use the analyzer between captures; an ended
	// capture holds its samples and needs it no more.
	if (device && (device->kind() == backend::DeviceKind::Hardware)) {
		bool in_use = false;
		for (const shared_ptr<Session> &other : host_.all_sessions()) {
			if (other->device() != device)
				continue;
			bool capture_session = false;
			for (const auto &entry : captures_)
				capture_session = capture_session || (entry.second.session == other);
			if (!capture_session ||
				(other->get_capture_state() != Session::Stopped))
				in_use = true;
		}
		if (!in_use)
			device->close();
	}

#ifdef __GLIBC__
	// The closed session is freed when this command returns, with the
	// last reference to it. glibc keeps freed memory for reuse instead of
	// giving it back, so a long-running server stayed at the memory of
	// its largest captures; give it back once the session is gone.
	QTimer::singleShot(0, []() { malloc_trim(0); });
#endif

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

		// A range with no samples is a mistake in the request; say where
		// the capture ends.
		const uint64_t samples = sample_count(*capture->session);
		if (range.first >= samples) {
			fail(error, ErrorInvalidRequest, tr("start_ms: the capture ends "
				"at %1 ms; give a start_ms before that.").arg(QString::number(
					samples * 1000.0 / samplerate, 'g', 6)));
			return QJsonValue();
		}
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
	QJsonArray files;
	if (!store(*capture->session, device_manager_, path,
		parameters.value("format").toString(), range, ratio, error, files))
		return QJsonValue();

	QJsonObject result;
	result["path"] = path;
	result["files"] = files;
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

#ifdef ENABLE_DECODE
namespace {

struct DecoderOutput
{
	const data::decode::Decoder *decoder;
	uint32_t class_id;
	QString name;
	QString description;
};

vector<DecoderOutput> decoder_outputs(data::DecodeSignal &signal)
{
	vector<DecoderOutput> outputs;
	for (const shared_ptr<data::decode::Decoder> &decoder : signal.decoder_stack())
		for (uint32_t i = 0; i < decoder->get_binary_class_count(); i++) {
			const data::decode::DecodeBinaryClassInfo *const info =
				decoder->get_binary_class(i);
			outputs.push_back({decoder.get(), i, QString::fromUtf8(info->name),
				QString::fromUtf8(info->description)});
		}
	return outputs;
}

/// The bytes of an output whose chunks start in [start, end), with the
/// sample of each byte.
void output_bytes(data::DecodeSignal &signal, const DecoderOutput &output,
	uint64_t start, uint64_t end, vector<uint8_t> &bytes,
	vector<uint64_t> &samples)
{
	const data::DecodeBinaryClass *const binary_class =
		signal.get_binary_data_class(0, output.decoder, output.class_id);
	if (!binary_class)
		return;

	const size_t count = signal.get_binary_data_chunk_count(0, output.decoder,
		output.class_id);
	for (size_t i = 0; i < count; i++) {
		const data::DecodeBinaryDataChunk &chunk = binary_class->chunks[i];
		if ((chunk.sample < start) || (chunk.sample >= end))
			continue;
		bytes.insert(bytes.end(), chunk.data.begin(), chunk.data.end());
		samples.insert(samples.end(), chunk.data.size(), chunk.sample);
	}
}

/// The name of an annotation row: its description, or for the one row of a
/// decoder without annotation rows, the decoder's name, as the window shows.
static QString row_name(const data::decode::Row *row)
{
	const QString description = row->description();
	return description.isEmpty() ?
		QString::fromUtf8(row->decoder()->name()) : description;
}

/**
 * The output to read when none is named: the first one with bytes in
 * [start, end), else the first. A decoder's first output can stay empty,
 * as uart's rx when only tx is wired. Its bytes are given back.
 */
static const DecoderOutput &default_output(data::DecodeSignal &signal,
	const vector<DecoderOutput> &outputs, uint64_t start, uint64_t end,
	vector<uint8_t> &bytes, vector<uint64_t> &samples)
{
	for (const DecoderOutput &output : outputs) {
		bytes.clear();
		samples.clear();
		output_bytes(signal, output, start, end, bytes, samples);
		if (!bytes.empty())
			return output;
	}
	return outputs.front();
}

std::deque<const data::decode::Annotation*> sorted_annotations(
	const data::DecodeSignal &signal)
{
	std::deque<const data::decode::Annotation*> annotations;
	signal.get_annotation_subset(annotations, 0, 0,
		std::numeric_limits<int64_t>::max());
	std::stable_sort(annotations.begin(), annotations.end(),
		[](const data::decode::Annotation *a, const data::decode::Annotation *b) {
			return a->start_sample() < b->start_sample();
		});
	return annotations;
}

QStringList lower_strings(const QJsonValue &value)
{
	QStringList list;
	for (const QJsonValue entry : value.toArray())
		list << entry.toString().toLower();
	return list;
}

} // namespace
#endif

#ifdef ENABLE_DECODE
/// A decoder option's value as add_decoder takes it.
static QJsonValue option_to_json(GVariant *value)
{
	if (g_variant_is_of_type(value, G_VARIANT_TYPE_STRING))
		return QString::fromUtf8(g_variant_get_string(value, nullptr));
	if (g_variant_is_of_type(value, G_VARIANT_TYPE_INT64))
		return (double)g_variant_get_int64(value);
	if (g_variant_is_of_type(value, G_VARIANT_TYPE_UINT64))
		return (double)g_variant_get_uint64(value);
	if (g_variant_is_of_type(value, G_VARIANT_TYPE_DOUBLE))
		return g_variant_get_double(value);
	gchar *const text = g_variant_print(value, false);
	const QString printed = QString::fromUtf8(text);
	g_free(text);
	return printed;
}
#endif

QJsonArray Commands::register_restored_decoders(Capture &capture)
{
	QJsonArray listed;
#ifdef ENABLE_DECODE
	for (const shared_ptr<data::SignalBase> &base : capture.session->signalbases()) {
		const shared_ptr<data::DecodeSignal> signal =
			std::dynamic_pointer_cast<data::DecodeSignal>(base);
		if (!signal || signal->decoder_stack().empty())
			continue;

		// The stack as add_decoder calls would have built it.
		QJsonArray stack;
		for (const shared_ptr<data::decode::Decoder> &decoder :
			signal->decoder_stack()) {
			QJsonObject channels;
			for (const data::decode::DecodeChannel &channel : signal->get_channels())
				if ((channel.decoder_ == decoder) && channel.assigned_signal)
					channels[channel.pdch_->id] = channel.assigned_signal->name();
			QJsonObject options;
			for (const auto &option : decoder->options())
				options[QString::fromStdString(option.first)] =
					option_to_json(option.second);

			QJsonObject entry;
			entry["decoder"] = decoder->get_srd_decoder()->id;
			entry["channels"] = channels;
			entry["options"] = options;
			stack.append(entry);
		}

		const int id = capture.next_decoder_id++;
		capture.decoders[id] = signal;
		watch_decoder(signal);
		QJsonObject &recorded = capture.decoder_settings[id];
		recorded["decoder"] = stack.first().toObject().value("decoder");
		recorded["stack"] = stack;

		QJsonArray outputs;
		for (const DecoderOutput &output : decoder_outputs(*signal))
			outputs.append(output.name);

		QJsonObject entry = recorded;
		entry["decoder_id"] = id;
		entry["outputs"] = outputs;
		listed.append(entry);

		// As add_decoder: the person working with an agent sees the text.
		if (!outputs.isEmpty() && caller_.restricted && !capture.terminal_shown)
			capture.terminal_shown =
				host_.show_terminal(capture.session, signal.get());
	}
#else
	(void)capture;
#endif
	return listed;
}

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

	// What the decoder decodes: "logic" for signals, else the output of the
	// decoder it is stacked on. One that cannot get it would fail at once.
	QStringList inputs;
	for (const GSList *l = decoder->inputs; l; l = l->next)
		inputs << (const char*)l->data;
	if (!parameters.contains("stack_on") && !inputs.contains("logic")) {
		discard_options();
		fail(error, ErrorInvalidRequest,
			tr("stack_on: the decoder %1 decodes the output of another decoder "
				"(%2), not logic signals; add that decoder first and give its "
				"id in stack_on.").arg(decoder_id, inputs.join(", ")));
		return QJsonValue();
	}
	if (parameters.contains("stack_on")) {
		const auto entry =
			capture->decoders.find(parameters.value("stack_on").toInt());
		if (entry != capture->decoders.end() &&
			!entry->second->decoder_stack().empty()) {
			const srd_decoder *const below =
				entry->second->decoder_stack().back()->get_srd_decoder();
			QStringList outputs;
			for (const GSList *l = below->outputs; l; l = l->next)
				outputs << (const char*)l->data;
			bool matches = false;
			for (const QString &input : inputs)
				matches = matches || outputs.contains(input);
			if (!matches) {
				discard_options();
				fail(error, ErrorInvalidRequest,
					tr("stack_on: the decoder %1 decodes %2, but decoder %3 (%4) "
						"gives %5.").arg(decoder_id, inputs.join(", "))
						.arg(entry->first).arg(QString::fromUtf8(below->id),
						outputs.isEmpty() ? tr("nothing") : outputs.join(", ")));
				return QJsonValue();
			}
		}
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
		id = capture->next_decoder_id++;
		capture->decoders[id] = signal;
		watch_decoder(signal);
	}

	const shared_ptr<data::decode::Decoder> instance = signal->decoder_stack().back();
	// The decoder takes references of its own; drop ours, so that the undo
	// below has none left to drop.
	for (auto &entry : option_values)
		instance->set_option(entry.first.toUtf8().constData(), entry.second);
	discard_options();
	option_values.clear();

	for (const data::decode::DecodeChannel &channel : signal->get_channels()) {
		if (channel.decoder_ != instance)
			continue;
		const auto assignment = assignments.find(channel.pdch_->id);
		if (assignment != assignments.end())
			signal->assign_signal(channel.id, assignment->second);
	}

	// Required channels that neither channels nor a signal of the same name
	// gave a signal: decoding would fail at once. The decoder is taken off
	// again, and its id is not used.
	// A decoder with only optional channels (uart: rx, tx) needs one of
	// them.
	QStringList missing, optional;
	bool any_assigned = false;
	for (const data::decode::DecodeChannel &channel : signal->get_channels()) {
		if (channel.decoder_ != instance)
			continue;
		any_assigned = any_assigned || channel.assigned_signal;
		if (channel.is_optional)
			optional << QString::fromUtf8(channel.pdch_->id);
		else if (!channel.assigned_signal)
			missing << QString::fromUtf8(channel.pdch_->id);
	}
	const bool none_of_optional = missing.isEmpty() && !optional.isEmpty() &&
		!any_assigned;
	if (!missing.isEmpty() || none_of_optional) {
		if (parameters.contains("stack_on"))
			signal->remove_decoder((int)signal->decoder_stack().size() - 1);
		else {
			capture->decoders.erase(id);
			capture->next_decoder_id--;
			capture->session->remove_decode_signal(signal);
		}
		discard_options();
		QStringList logic_names;
		for (const shared_ptr<data::SignalBase> &base :
			capture->session->signalbases())
			if (base->type() == data::SignalBase::LogicChannel)
				logic_names << base->name();
		if (none_of_optional) {
			fail(error, ErrorInvalidRequest,
				tr("channels: the decoder %1 needs at least one of %2; give "
					"it a logic signal, such as {\"%3\": \"%4\"}.").arg(
					decoder_id, optional.join(", "), optional.first(),
					logic_names.value(0)));
			return QJsonValue();
		}
		QString example;
		for (int i = 0; i < missing.size(); i++)
			example += QString("%1\"%2\": \"%3\"").arg(i ? ", " : "", missing[i],
				logic_names.value(std::min(i + (int)assignments.size(),
					(int)logic_names.size() - 1)));
		fail(error, ErrorInvalidRequest,
			tr("channels: the decoder %1 needs %2 as well; give each a logic "
				"signal, such as {%3}.").arg(decoder_id, missing.join(", "),
				example));
		return QJsonValue();
	}

	signal->begin_decode();

	QJsonObject settings;
	settings["decoder"] = parameters.value("decoder");
	settings["channels"] = parameters.value("channels").toObject();
	settings["options"] = parameters.value("options").toObject();
	QJsonObject &recorded = capture->decoder_settings[id];
	QJsonArray stack = recorded.value("stack").toArray();
	stack.append(settings);
	recorded["stack"] = stack;
	if (!recorded.contains("decoder"))
		recorded["decoder"] = parameters.value("decoder");

	QJsonArray outputs;
	for (const DecoderOutput &output : decoder_outputs(*signal))
		outputs.append(output.name);

	// The person working with an agent sees decoded text in the window as
	// soon as there is some; a view the user closed is not reopened here.
	if (!outputs.isEmpty() && caller_.restricted && !capture->terminal_shown)
		capture->terminal_shown =
			host_.show_terminal(capture->session, signal.get());

	QJsonObject result;
	result["decoder_id"] = id;
	result["capture_id"] = parameters.value("capture_id").toInt();
	result["outputs"] = outputs;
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
	capture->decoder_settings.erase(id);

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
	}, DecodeWaitTimeout, [&]() {
		Progress decoding;
		decoding.progress = (double)signal->get_decoded_sample_count(0, false);
		decoding.total = (double)total;
		decoding.message = "decoding";
		return decoding;
	});

	if (!signal->get_error_message().isEmpty() || !decoded) {
		fail(error, ErrorDecoder, decoded ?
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
	if (iso && !session.acquisition_start_known()) {
		fail(error, ErrorInvalidRequest, tr("iso_timestamps: the recording "
			"start of capture %1 is not known: its file has no setup file "
			"(.pvs) that holds it. Leave iso_timestamps out to get times from "
			"the start of the capture.").arg(parameters.value("capture_id")
				.toInt()));
		return QJsonValue();
	}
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
			{"row", row_name(annotation->row())},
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
	result["files"] = QJsonArray({path});
	result["rows"] = rows;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}


shared_ptr<data::DecodeSignal> Commands::find_decoder(const Capture &capture,
	const QJsonObject &parameters, CommandError &error) const
{
	const int id = parameters.value("decoder_id").toInt();
	const auto entry = capture.decoders.find(id);
	if (entry == capture.decoders.end()) {
		QStringList ids;
		for (const auto &decoder : capture.decoders)
			ids << QString::number(decoder.first);
		fail(error, ErrorInvalidRequest, ids.isEmpty() ?
			tr("decoder_id: there is no decoder %1 in this capture; it has "
				"none.").arg(id) :
			tr("decoder_id: there is no decoder %1 in this capture; its "
				"decoders are %2.").arg(id).arg(ids.join(", ")));
		return nullptr;
	}

	return entry->second;
}

bool Commands::wait_for_decoder(const Capture &capture,
	const shared_ptr<data::DecodeSignal> &signal, bool &complete,
	CommandError &error) const
{
#ifdef ENABLE_DECODE
	const auto decoded_all = [&]() {
		return signal->get_decoded_sample_count(0, false) >=
			(int64_t)sample_count(*capture.session);
	};

	const bool ended = capture_finished(capture);
	if (ended && !wait_until([&]() {
		return !signal->get_error_message().isEmpty() || decoded_all();
	}, DecodeWaitTimeout, [&]() {
		Progress decoding;
		decoding.progress = (double)signal->get_decoded_sample_count(0, false);
		decoding.total = (double)sample_count(*capture.session);
		decoding.message = "decoding";
		return decoding;
	}))
		return fail(error, ErrorDecoder,
			tr("The decoder did not finish in time."));

	if (!signal->get_error_message().isEmpty())
		return fail(error, ErrorDecoder,
			tr("The decoder reported: %1").arg(signal->get_error_message()));

	complete = ended && decoded_all();
	return true;
#else
	(void)capture;
	(void)signal;
	complete = false;
	return fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
#endif
}

bool Commands::sample_range(const Capture &capture,
	const QJsonObject &parameters, uint64_t &start, uint64_t &end,
	CommandError &error) const
{
	const double samplerate = configured_samplerate(*capture.session);
	const double start_ms = parameters.value("start_ms").toDouble(0);

	start = (uint64_t)std::llround(std::max(0.0, start_ms) * samplerate / 1000);
	end = std::numeric_limits<uint64_t>::max();

	if (parameters.contains("end_ms")) {
		const double end_ms = parameters.value("end_ms").toDouble();
		if ((start_ms < 0) || (end_ms <= start_ms))
			return fail(error, ErrorInvalidRequest,
				tr("end_ms: the range must have start_ms of 0 or more and "
					"end_ms greater than start_ms."));
		end = (uint64_t)std::llround(end_ms * samplerate / 1000);
	} else if (start_ms < 0)
		return fail(error, ErrorInvalidRequest,
			tr("start_ms: the value must be 0 or more."));

	return true;
}

static bool read_paging(const QJsonObject &parameters, int default_limit,
	int max_limit, uint64_t &offset, uint64_t &limit, CommandError &error)
{
	const double given_offset = parameters.value("offset").toDouble(0);
	const double given_limit = parameters.value("limit").toDouble(default_limit);

	if (given_offset < 0)
		return fail(error, ErrorInvalidRequest,
			Commands::tr("offset: the value must be 0 or more."));
	if ((given_limit < 1) || (given_limit > max_limit))
		return fail(error, ErrorInvalidRequest,
			Commands::tr("limit: the value must be between 1 and %1.").arg(max_limit));

	offset = (uint64_t)given_offset;
	limit = (uint64_t)given_limit;
	return true;
}

QJsonValue Commands::get_decoder_rows(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();
	const shared_ptr<data::DecodeSignal> signal =
		find_decoder(*capture, parameters, error);
	if (!signal)
		return QJsonValue();

	uint64_t offset = 0, limit = 0, start = 0, end = 0;
	bool complete = false;
	if (!read_paging(parameters, 500, 5000, offset, limit, error) ||
		!sample_range(*capture, parameters, start, end, error) ||
		!wait_for_decoder(*capture, signal, complete, error))
		return QJsonValue();

	const QStringList classes = lower_strings(parameters.value("classes"));
	const QStringList rows = lower_strings(parameters.value("rows"));
	const QString filter = parameters.value("filter").toString();
	const double samplerate = configured_samplerate(*capture->session);

	// A name the decoders do not have is a mistake, not a filter that
	// matches nothing: refuse it, naming the ones they have.
	QStringList row_names, class_names;
	for (const shared_ptr<data::decode::Decoder> &decoder : signal->decoder_stack()) {
		for (const data::decode::Row *row : decoder->get_rows())
			if (!row_names.contains(row_name(row)))
				row_names << row_name(row);
		for (const data::decode::AnnotationClass *ann_class : decoder->ann_classes())
			if (!class_names.contains(QString::fromUtf8(ann_class->description)))
				class_names << QString::fromUtf8(ann_class->description);
	}
	const auto check_names = [&](const QString &parameter,
		const QStringList &known) {
		QStringList lower_known;
		for (const QString &name : known)
			lower_known << name.toLower();
		QStringList unknown;
		for (const QJsonValue value : parameters.value(parameter).toArray())
			if (!lower_known.contains(value.toString().toLower()))
				unknown << value.toString();
		if (!unknown.isEmpty())
			return fail(error, ErrorInvalidRequest,
				tr("%1: the decoder has no %2; it has %3.").arg(parameter,
					unknown.join(", "), known.join(", ")));
		return true;
	};
	if (!check_names("rows", row_names) || !check_names("classes", class_names))
		return QJsonValue();

	vector<const data::decode::Annotation*> matching;
	for (const data::decode::Annotation *annotation : sorted_annotations(*signal)) {
		if ((annotation->start_sample() < start) || (annotation->start_sample() >= end))
			continue;
		if (!classes.isEmpty() &&
			!classes.contains(annotation->ann_class_description().toLower()))
			continue;
		if (!rows.isEmpty() &&
			!rows.contains(row_name(annotation->row()).toLower()))
			continue;
		if (!filter.isEmpty() &&
			!annotation->longest_annotation().contains(filter, Qt::CaseInsensitive) &&
			!annotation->ann_class_description().contains(filter, Qt::CaseInsensitive) &&
			!row_name(annotation->row()).contains(filter, Qt::CaseInsensitive))
			continue;
		matching.push_back(annotation);
	}

	QJsonArray page;
	for (uint64_t i = offset; (i < matching.size()) && (i < offset + limit); i++) {
		const data::decode::Annotation *const annotation = matching[i];
		QJsonObject row;
		row["sample"] = (double)annotation->start_sample();
		row["time"] = annotation->start_sample() / samplerate;
		row["decoder"] = annotation->row()->decoder()->name();
		row["row"] = row_name(annotation->row());
		row["class"] = annotation->ann_class_description();
		row["value"] = annotation->longest_annotation();
		page.append(row);
	}

	const uint64_t next = offset + page.size();
	QJsonObject result;
	result["rows"] = page;
	result["offset"] = (double)offset;
	result["total"] = (double)matching.size();
	result["next_offset"] = (next < matching.size()) ?
		QJsonValue((double)next) : QJsonValue();
	result["complete"] = complete;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

#ifdef ENABLE_DECODE
/**
 * The lines of bytes (each ending after an LF) that match pattern, from the
 * line holding byte first on, at most max_matches of them. A line is
 * converted on its own, as get_decoder_text pages are: no conversion state
 * crosses an LF. Returns matches, offset (where the search started) and
 * next_offset (the line after the last match when there may be more).
 */
static QJsonObject find_text_lines(const vector<uint8_t> &bytes,
	const vector<uint64_t> &samples, uint64_t first, uint64_t max_matches,
	data::TextEncoding encoding, data::EscapeMode escapes,
	const QRegularExpression &pattern, double samplerate)
{
	// Longest text returned for one matching line.
	const int MaxLineText = 1000;

	// Start at the beginning of the line holding first.
	while ((first > 0) && (bytes[first - 1] != '\n'))
		first--;
	double line_number = 1 + std::count(bytes.begin(), bytes.begin() + first, '\n');

	QJsonArray matches;
	uint64_t line_start = first;
	uint64_t next_offset = bytes.size();
	while (line_start < bytes.size()) {
		const auto lf = std::find(bytes.begin() + line_start, bytes.end(), '\n');
		const uint64_t line_end = (lf == bytes.end()) ?
			bytes.size() : (uint64_t)(lf - bytes.begin()) + 1;

		if (matches.size() == (qsizetype)max_matches) {
			next_offset = line_start;
			break;
		}

		QString text = data::bytes_to_text(vector<uint8_t>(bytes.begin() +
			line_start, bytes.begin() + line_end), encoding, escapes);
		if (text.endsWith('\n'))
			text.chop(1);
		if (pattern.match(text).hasMatch()) {
			QJsonObject match;
			match["line"] = line_number;
			match["offset"] = (double)line_start;
			match["time"] = (samplerate > 0) ?
				QJsonValue(samples[line_start] / samplerate) : QJsonValue();
			match["text"] = text.left(MaxLineText);
			matches.append(match);
		}

		line_start = line_end;
		line_number++;
	}

	QJsonObject result;
	result["matches"] = matches;
	result["offset"] = (double)first;
	result["next_offset"] = (next_offset < bytes.size()) ?
		QJsonValue((double)next_offset) : QJsonValue();
	return result;
}
#endif

QJsonValue Commands::get_decoder_text(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();
	const shared_ptr<data::DecodeSignal> signal =
		find_decoder(*capture, parameters, error);
	if (!signal)
		return QJsonValue();

	data::TextEncoding encoding = data::TextEncoding::Ascii;
	data::parse_text_encoding(parameters.value("encoding").toString("ascii"),
		encoding);
	const data::EscapeMode escapes =
		(parameters.value("escapes").toString("strip") == "keep") ?
		data::EscapeMode::Keep : data::EscapeMode::Strip;

	const bool searching = parameters.contains("find");
	QRegularExpression pattern;
	if (searching) {
		const QString find = parameters.value("find").toString();
		if (find.isEmpty()) {
			fail(error, ErrorInvalidRequest, tr("find: the text must not be "
				"empty."));
			return QJsonValue();
		}
		if (encoding == data::TextEncoding::Hex) {
			fail(error, ErrorInvalidRequest, tr("find: the hex encoding has "
				"no lines to search; use ascii, utf-8 or latin-1."));
			return QJsonValue();
		}
		pattern = parameters.value("regex").toBool(false) ?
			QRegularExpression(find) :
			QRegularExpression(QRegularExpression::escape(find),
				QRegularExpression::CaseInsensitiveOption);
		if (!pattern.isValid()) {
			fail(error, ErrorInvalidRequest, tr("find: the regular expression "
				"is not valid: %1.").arg(pattern.errorString()));
			return QJsonValue();
		}
	}

	uint64_t offset = 0, limit = 0, start = 0, end = 0;
	bool complete = false;
	if (!read_paging(parameters, searching ? 100 : 65536,
			searching ? 1000 : 1048576, offset, limit, error) ||
		!sample_range(*capture, parameters, start, end, error) ||
		!wait_for_decoder(*capture, signal, complete, error))
		return QJsonValue();

	const vector<DecoderOutput> outputs = decoder_outputs(*signal);
	QStringList names;
	for (const DecoderOutput &output : outputs)
		names << output.name;
	if (outputs.empty()) {
		fail(error, ErrorInvalidRequest, tr("decoder_id: this decoder has no "
			"byte output; use get_decoder_rows."));
		return QJsonValue();
	}

	const QString wanted = parameters.value("output").toString();
	vector<uint8_t> bytes;
	vector<uint64_t> samples;
	const DecoderOutput *chosen = wanted.isEmpty() ?
		&default_output(*signal, outputs, start, end, bytes, samples) : nullptr;
	for (const DecoderOutput &output : outputs)
		if (!chosen && ((output.name.compare(wanted, Qt::CaseInsensitive) == 0) ||
			(output.description.compare(wanted, Qt::CaseInsensitive) == 0)))
			chosen = &output;
	if (!chosen) {
		fail(error, ErrorInvalidRequest, tr("output: there is no output \"%1\"; "
			"the outputs are %2.").arg(wanted, names.join(", ")));
		return QJsonValue();
	}

	if (!wanted.isEmpty())
		output_bytes(*signal, *chosen, start, end, bytes, samples);

	const uint64_t total = bytes.size();
	const double samplerate = configured_samplerate(*capture->session);

	if (searching) {
		QJsonObject result = find_text_lines(bytes, samples, std::min(offset,
			total), limit, encoding, escapes, pattern, samplerate);
		result["output"] = chosen->name;
		result["outputs"] = QJsonArray::fromStringList(names);
		result["encoding"] = data::text_encoding_names().at((int)encoding);
		result["total_bytes"] = (double)total;
		result["complete"] = complete;
		return result;
	}

	const uint64_t first = std::min(offset, total);
	const uint64_t cut = (first < total) ? data::safe_text_cut(bytes, first,
		std::min(total, first + limit), encoding) : total;

	const vector<uint8_t> piece(bytes.begin() + first, bytes.begin() + cut);

	QJsonObject result;
	result["text"] = data::bytes_to_text(piece, encoding, escapes, first);
	result["output"] = chosen->name;
	result["outputs"] = QJsonArray::fromStringList(names);
	result["encoding"] = data::text_encoding_names().at((int)encoding);
	result["offset"] = (double)first;
	result["bytes"] = (double)(cut - first);
	result["total_bytes"] = (double)total;
	result["next_offset"] = (cut < total) ? QJsonValue((double)cut) : QJsonValue();
	result["complete"] = complete;

	int errors = 0;
	if (cut > first) {
		result["first_byte_time"] = samples[first] / samplerate;
		result["last_byte_time"] = samples[cut - 1] / samplerate;
		for (const data::decode::Annotation *annotation : sorted_annotations(*signal))
			if ((annotation->start_sample() >= samples[first]) &&
				(annotation->start_sample() <= samples[cut - 1]) &&
				annotation->ann_class_description().contains("error",
					Qt::CaseInsensitive))
				errors++;
	}
	result["errors"] = errors;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

QJsonValue Commands::export_decoder_output(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();
	const shared_ptr<data::DecodeSignal> signal =
		find_decoder(*capture, parameters, error);
	if (!signal)
		return QJsonValue();

	bool complete = false;
	if (!wait_for_decoder(*capture, signal, complete, error))
		return QJsonValue();

	const vector<DecoderOutput> outputs = decoder_outputs(*signal);
	const QString wanted = parameters.value("output").toString();
	const DecoderOutput *chosen = nullptr;
	vector<uint8_t> bytes;
	vector<uint64_t> samples;
	if (wanted.isEmpty() && !outputs.empty())
		chosen = &default_output(*signal, outputs, 0,
			std::numeric_limits<uint64_t>::max(), bytes, samples);
	QStringList names;
	for (const DecoderOutput &output : outputs) {
		names << output.name;
		if (!chosen && (
			(output.name.compare(wanted, Qt::CaseInsensitive) == 0) ||
			(output.description.compare(wanted, Qt::CaseInsensitive) == 0)))
			chosen = &output;
	}
	if (!chosen) {
		fail(error, ErrorInvalidRequest, outputs.empty() ?
			tr("decoder_id: this decoder has no byte output.") :
			tr("output: there is no output \"%1\"; the outputs are %2.")
				.arg(wanted, names.join(", ")));
		return QJsonValue();
	}

	QString path;
	if (!resolve_path(parameters.value("path").toString(), PathUse::Write,
		parameters.value("overwrite").toBool(false), path, error))
		return QJsonValue();

	if (!wanted.isEmpty())
		output_bytes(*signal, *chosen, 0, std::numeric_limits<uint64_t>::max(),
			bytes, samples);

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
		(file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()) !=
			(qint64)bytes.size())) {
		fail(error, ErrorExportFailed,
			tr("path: the file %1 could not be written.").arg(path));
		return QJsonValue();
	}

	QJsonObject result;
	result["path"] = path;
	result["files"] = QJsonArray({path});
	result["bytes"] = (double)bytes.size();
	result["output"] = chosen->name;
	result["complete"] = complete;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

QJsonValue Commands::show_terminal(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	shared_ptr<data::DecodeSignal> signal;
	if (parameters.contains("decoder_id")) {
		signal = find_decoder(*capture, parameters, error);
		if (!signal)
			return QJsonValue();
	} else
		for (const auto &entry : capture->decoders)
			if (!signal && !decoder_outputs(*entry.second).empty())
				signal = entry.second;

	if (!signal || decoder_outputs(*signal).empty()) {
		fail(error, ErrorInvalidRequest, tr("decoder_id: the capture has no "
			"decoder with a text output; add one first, for example uart."));
		return QJsonValue();
	}

	QJsonObject result;
	result["shown"] = host_.show_terminal(capture->session, signal.get());
	capture->terminal_shown = capture->terminal_shown || result["shown"].toBool();
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

static const double StandardBauds[] = {300, 600, 1200, 2400, 4800, 9600,
	14400, 19200, 28800, 38400, 57600, 76800, 115200, 230400, 250000, 460800,
	500000, 921600, 1000000, 1500000, 2000000, 3000000, 4000000};
static const size_t MaxPulses = 200000;
static const double MaxBaudError = 5.0; // percent

/**
 * Guesses UART settings from pulse widths: the shortest common pulses are
 * one bit, nearly all pulses shorter than a frame are whole numbers of
 * bits, and some are longer than one bit (which tells a UART from a clock).
 * Pulses shorter than a bit, such as a glitch at power-up, and lows longer
 * than a frame, such as a board that is off or a break, are left out.
 * Returns an empty object when the widths do not fit.
 */
static QJsonObject uart_guess(const vector<uint64_t> &widths,
	double samplerate, bool idle_high)
{
	if (widths.size() < 8)
		return QJsonObject();

	// One bit: the shortest width that, with the widths up to 1.5 times
	// it, makes up a common share of the pulses. Rarer shorter ones are
	// glitches.
	vector<uint64_t> sorted = widths;
	std::sort(sorted.begin(), sorted.end());
	const size_t common = std::max<size_t>(3, sorted.size() / 20);
	size_t first = 0, last = 0;
	for (; first < sorted.size(); first++) {
		if (sorted[first] < 2)
			continue;
		last = std::upper_bound(sorted.begin(), sorted.end(),
			(uint64_t)(1.5 * sorted[first])) - sorted.begin();
		if (last - first >= common)
			break;
	}
	if ((first == sorted.size()) || (first > sorted.size() / 10))
		return QJsonObject(); // no common shortest pulse, or mostly noise

	const uint64_t shortest = sorted[first];
	const size_t glitches = first;
	double bit = std::accumulate(sorted.begin() + first, sorted.begin() + last,
		0.0) / (last - first);

	// Refine the bit time over all pulses that are whole numbers of bits.
	double total_width = 0, total_bits = 0;
	int considered = 0, fitting = 0, longer = 0;
	for (const uint64_t width : widths) {
		const double bits = width / bit;
		if ((bits > 12) || (width < shortest))
			continue; // the gap between frames, or a glitch
		considered++;
		const double whole = std::round(bits);
		if ((whole >= 1) && (std::fabs(bits - whole) <= 0.25)) {
			fitting++;
			total_width += width;
			total_bits += whole;
			if (whole >= 2)
				longer++;
		}
	}

	if ((considered == 0) || (fitting < 0.9 * considered) || (longer == 0))
		return QJsonObject();

	bit = total_width / total_bits;
	const double measured = samplerate / bit;
	double baud = StandardBauds[0];
	for (const double candidate : StandardBauds)
		if (std::fabs(candidate - measured) < std::fabs(baud - measured))
			baud = candidate;

	const double error = std::fabs(measured - baud) / baud * 100;
	if (error > MaxBaudError)
		return QJsonObject();

	QJsonObject guess;
	guess["baud"] = baud;
	guess["measured_baud"] = std::round(measured);
	guess["error_percent"] = std::round(error * 100) / 100;
	guess["bit_samples"] = bit;
	guess["idle"] = idle_high ? "high" : "low";
	guess["invert"] = !idle_high;
	guess["glitches"] = (double)glitches;
	return guess;
}

/**
 * True when the widths repeat with one period: nearly all pairs of
 * neighbouring pulses (one high, one low) last as long as the median pair,
 * whatever their duty cycle, and the pulses of each level are steady (a
 * standard deviation within 5 % of their mean, or one sample, which
 * sampling alone causes). UART data and other irregular signals are not;
 * nor are short pulses whose pairs only look alike because the allowed
 * difference of two samples is large next to them.
 *
 * leading and trailing are the parts of pulses before the first and after
 * the last edge, cut by the range; 0 when not known. Cut pulses of a
 * periodic signal are never longer than whole ones, so one longer by more
 * than a period (idle time around a burst of a clock) makes the signal not
 * periodic; a clock that starts or stops a little inside the range still
 * is.
 */
static bool periodic(const vector<uint64_t> &widths, uint64_t leading,
	uint64_t trailing)
{
	vector<uint64_t> periods;
	for (size_t i = 0; i + 1 < widths.size(); i += 2)
		periods.push_back(widths[i] + widths[i + 1]);
	if (periods.size() < 4)
		return false;

	vector<uint64_t> sorted = periods;
	std::sort(sorted.begin(), sorted.end());
	const double median = sorted[sorted.size() / 2];
	const double tolerance = std::max(2.0, 0.05 * median);

	size_t matching = 0;
	for (const uint64_t period : periods)
		if (std::fabs(period - median) <= tolerance)
			matching++;
	if (matching < 0.9 * periods.size())
		return false;

	// The pulses alternate between the two levels.
	for (size_t first = 0; first < 2; first++) {
		double sum = 0, squares = 0;
		size_t count = 0;
		for (size_t i = first; i < widths.size(); i += 2) {
			sum += widths[i];
			squares += (double)widths[i] * widths[i];
			count++;
		}
		const double mean = sum / count;
		const double deviation = std::sqrt(std::max(0.0,
			squares / count - mean * mean));
		if (deviation > std::max(0.05 * mean, 1.0))
			return false;
	}

	// The level before the first edge is that of the pulses at odd
	// positions; the level after the last edge that of the last pulse but
	// one.
	const auto longest = [&widths](size_t first) {
		uint64_t value = 0;
		for (size_t i = first; i < widths.size(); i += 2)
			value = std::max(value, widths[i]);
		return value;
	};
	const auto too_long = [median](uint64_t cut, uint64_t whole) {
		return cut > whole + median;
	};
	if (too_long(leading, longest(1)) ||
		too_long(trailing, longest(widths.size() % 2)))
		return false;
	return true;
}

/**
 * The samples [start, end) of start_ms and end_ms; end is the largest
 * value when end_ms is not given. False, with the error set, for a range
 * that is not one.
 */
static bool ms_range(const QJsonObject &parameters, double samplerate,
	uint64_t samples, uint64_t &start, uint64_t &end, CommandError &error)
{
	const double start_ms = parameters.value("start_ms").toDouble(0);
	if ((start_ms < 0) || (parameters.contains("end_ms") &&
		(parameters.value("end_ms").toDouble() <= start_ms))) {
		fail(error, ErrorInvalidRequest, Commands::tr("end_ms: the range must "
			"have start_ms of 0 or more and end_ms greater than start_ms."));
		return false;
	}
	start = (uint64_t)std::llround(start_ms * samplerate / 1000);
	// A range with no samples is a mistake in the request, not a capture
	// without signals; say where the capture ends. A range that runs over
	// the end is read up to it.
	if (parameters.contains("start_ms") && (start >= samples)) {
		fail(error, ErrorInvalidRequest, Commands::tr("start_ms: the capture "
			"ends at %1 ms; give a start_ms before that.").arg(QString::number(
				samples * 1000.0 / samplerate, 'g', 6)));
		return false;
	}
	end = parameters.contains("end_ms") ?
		(uint64_t)std::llround(parameters.value("end_ms").toDouble() *
			samplerate / 1000) : std::numeric_limits<uint64_t>::max();
	return true;
}

/// What analyze_channels reports for one logic channel.
static QJsonObject channel_activity(const data::SignalBase &base,
	uint64_t start, uint64_t end, double samplerate);

QJsonValue Commands::analyze_channels(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const Session &session = *capture->session;
	const double samplerate = session.get_samplerate();
	uint64_t start = 0, end = 0;
	if (!ms_range(parameters, samplerate, sample_count(session), start,
		end, error))
		return QJsonValue();

	QStringList wanted;
	for (const QJsonValue entry : parameters.value("channels").toArray())
		wanted << entry.toString();

	QStringList logic_names;
	QJsonArray channels;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		if (base->type() != data::SignalBase::LogicChannel)
			continue;
		logic_names << base->name();
		if (wanted.isEmpty() ? !base->enabled() : !wanted.contains(base->name()))
			continue;

		channels.append(channel_activity(*base, start, end, samplerate));
	}

	for (const QString &name : wanted)
		if (!logic_names.contains(name)) {
			fail(error, ErrorInvalidRequest, tr("channels: there is no logic "
				"channel \"%1\"; the logic channels are %2.").arg(name,
					logic_names.join(", ")));
			return QJsonValue();
		}

	QJsonObject result;
	result["channels"] = channels;
	result["samplerate"] = samplerate;
	return result;
}

static QJsonObject channel_activity(const data::SignalBase &base,
	uint64_t start, uint64_t end, double samplerate)
{
	QJsonObject entry;
	entry["channel"] = base.name();

	const shared_ptr<data::Logic> logic = base.logic_data();
	if (!logic || logic->logic_segments().empty()) {
		entry["active"] = false;
		entry["edges"] = 0;
		return entry;
	}

	{
		data::LogicSegment &segment = *logic->logic_segments().front();
		const int bit = base.logic_bit_index();
		const data::logicanalysis::PulseWidths pulses =
			data::logicanalysis::pulse_widths(segment, bit, start, end, MaxPulses);
		const bool idle_high = pulses.samples &&
			(2 * pulses.high_samples >= pulses.samples);

		entry["edges"] = (double)pulses.edges;
		entry["active"] = pulses.edges > 2;
		entry["idle_level"] = idle_high ? "high" : "low";
		entry["high_fraction"] = pulses.samples ?
			(double)pulses.high_samples / pulses.samples : 0.0;

		if (!pulses.widths.empty()) {
			vector<uint64_t> sorted = pulses.widths;
			std::sort(sorted.begin(), sorted.end());
			const uint64_t shortest = sorted.front();
			const uint64_t median = sorted[sorted.size() / 2];
			entry["min_pulse"] = QJsonObject({{"samples", (double)shortest},
				{"us", shortest / samplerate * 1e6}});
			entry["typical_pulse"] = QJsonObject({{"samples", (double)median},
				{"us", median / samplerate * 1e6}});
		}

		QJsonObject guess = uart_guess(pulses.widths, samplerate, idle_high);
		if (!guess.isEmpty()) {
			// The arguments of add_decoder for this guess, to pass on as
			// they are. Whether the channel is rx or tx cannot be told.
			QJsonObject options;
			options["baudrate"] = guess.value("baud");
			if (!idle_high)
				options["invert_rx"] = "yes";
			QJsonObject arguments;
			arguments["decoder"] = "uart";
			arguments["channels"] = QJsonObject({{"rx", base.name()}});
			arguments["options"] = options;
			guess["add_decoder"] = arguments;
		}
		entry["uart_guess"] = guess.isEmpty() ? QJsonValue() : QJsonValue(guess);

		// Pulses beyond the limit are not in widths, so the stretch after
		// the last edge cannot be compared then.
		const bool all_widths = pulses.widths.size() + 1 == pulses.edges;
		if (guess.isEmpty() && (pulses.edges > 2) && periodic(pulses.widths,
				pulses.leading, all_widths ? pulses.trailing : 0)) {
			const data::logicanalysis::RangeMetrics metrics =
				data::logicanalysis::range_metrics(segment, bit, start, end,
					samplerate);
			if (metrics.has_frequency) {
				entry["frequency"] = metrics.frequency;
				entry["duty_cycle"] = metrics.duty_cycle;
			}
		}
	}

	return entry;
}

QJsonValue Commands::list_decoders(const QJsonObject &parameters,
	CommandError &error)
{
#ifdef ENABLE_DECODE
	(void)error;
	const QString filter = parameters.value("filter").toString();

	const auto strings = [](const GSList *list) {
		QJsonArray result;
		for (const GSList *l = list; l; l = l->next)
			result.append(QString::fromUtf8((const char*)l->data));
		return result;
	};
	const auto pairs = [](const GSList *list) {
		QJsonArray result;
		for (const GSList *l = list; l; l = l->next) {
			const char *const *const pair = (const char *const *)l->data;
			result.append(QJsonObject({{"id", QString::fromUtf8(pair[0])},
				{"description", QString::fromUtf8(pair[1])}}));
		}
		return result;
	};
	const auto channels = [](const GSList *list, bool required) {
		QJsonArray result;
		for (const GSList *l = list; l; l = l->next) {
			const srd_channel *const channel = (const srd_channel*)l->data;
			result.append(QJsonObject({{"id", QString::fromUtf8(channel->id)},
				{"name", QString::fromUtf8(channel->name)},
				{"description", QString::fromUtf8(channel->desc)},
				{"required", required}}));
		}
		return result;
	};

	vector<const srd_decoder*> decoders;
	for (const GSList *l = srd_decoder_list(); l; l = l->next)
		decoders.push_back((const srd_decoder*)l->data);
	std::sort(decoders.begin(), decoders.end(),
		[](const srd_decoder *a, const srd_decoder *b) {
			return strcmp(a->id, b->id) < 0; });

	QJsonArray list;
	for (const srd_decoder *decoder : decoders) {
		const QString id = QString::fromUtf8(decoder->id);
		const QString name = QString::fromUtf8(decoder->name);
		const QString longname = QString::fromUtf8(decoder->longname);
		if (!filter.isEmpty() && !id.contains(filter, Qt::CaseInsensitive) &&
			!name.contains(filter, Qt::CaseInsensitive) &&
			!longname.contains(filter, Qt::CaseInsensitive))
			continue;

		QJsonArray all_channels = channels(decoder->channels, true);
		for (const QJsonValue channel : channels(decoder->opt_channels, false))
			all_channels.append(channel);

		QJsonArray options;
		for (const GSList *l = decoder->options; l; l = l->next) {
			const srd_decoder_option *const option =
				(const srd_decoder_option*)l->data;
			QJsonObject entry;
			entry["id"] = QString::fromUtf8(option->id);
			entry["description"] = QString::fromUtf8(option->desc);
			entry["default"] = option_to_json(option->def);
			QJsonArray values;
			for (const GSList *v = option->values; v; v = v->next)
				values.append(option_to_json((GVariant*)v->data));
			if (!values.isEmpty())
				entry["values"] = values;
			options.append(entry);
		}

		QJsonObject entry;
		entry["id"] = id;
		entry["name"] = name;
		entry["longname"] = longname;
		entry["description"] = QString::fromUtf8(decoder->desc);
		entry["inputs"] = strings(decoder->inputs);
		entry["outputs"] = strings(decoder->outputs);
		entry["channels"] = all_channels;
		entry["options"] = options;
		const QJsonArray annotations = pairs(decoder->annotations);
		entry["annotations"] = annotations;
		entry["binary_outputs"] = pairs(decoder->binary);

		// The rows annotations are shown in; their descriptions are what
		// get_decoder_rows's rows filter takes.
		QJsonArray rows;
		for (const GSList *l = decoder->annotation_rows; l; l = l->next) {
			const srd_decoder_annotation_row *const row =
				(const srd_decoder_annotation_row*)l->data;
			QJsonArray classes;
			for (const GSList *c = row->ann_classes; c; c = c->next) {
				const int index = GPOINTER_TO_INT(c->data);
				if ((index >= 0) && (index < annotations.size()))
					classes.append(annotations[index]);
			}
			rows.append(QJsonObject({{"id", QString::fromUtf8(row->id)},
				{"description", QString::fromUtf8(row->desc)},
				{"classes", classes}}));
		}
		entry["annotation_rows"] = rows;
		list.append(entry);
	}

	QJsonObject result;
	result["decoders"] = list;
	return result;
#else
	(void)parameters;
	fail(error, ErrorInvalidRequest,
		tr("This build has no protocol decoder support."));
	return QJsonValue();
#endif
}

/// Samples detect_protocols decodes, at most, to check a candidate.
static const uint64_t VerifySamples = 2000000;

#ifdef ENABLE_DECODE
namespace {

/// What a check of a candidate by decoding found.
struct Verification
{
	bool ran = false;
	QString error;
	uint64_t annotations = 0;
	uint64_t problems = 0;   ///< Warnings and errors among them.
	uint64_t units = 0;      ///< Bytes, words, bits or frames among them.
	uint64_t samples = 0;
	std::vector<bool> problem_class;
	std::vector<bool> unit_class;
};

/// The annotation classes that count one byte, word, bit or frame of each
/// protocol detect_protocols offers: what its warnings are counted against.
const map<QString, QStringList> UnitClasses = {
	{"uart", {"rx-data", "tx-data"}},
	{"i2c", {"address-read", "address-write", "data-read", "data-write"}},
	{"spi", {"miso-data", "mosi-data"}},
	{"onewire_link", {"bit"}},
	{"can", {"sof"}}};

void count_annotation(srd_proto_data *pdata, void *data)
{
	Verification *const verification = (Verification*)data;
	const srd_proto_data_annotation *const annotation =
		(const srd_proto_data_annotation*)pdata->data;
	verification->annotations++;
	if ((annotation->ann_class < 0) ||
		((size_t)annotation->ann_class >= verification->problem_class.size()))
		return;
	if (verification->problem_class[annotation->ann_class])
		verification->problems++;
	if (verification->unit_class[annotation->ann_class])
		verification->units++;
}

/**
 * Runs a candidate's decoder over [start, end) of a segment in a session
 * of its own, in this thread, and counts its annotations. Nothing is added
 * to the capture.
 */
Verification verify_candidate(const data::protocoldetect::Candidate &candidate,
	data::LogicSegment &segment, const map<QString, int> &bits,
	double samplerate, uint64_t start, uint64_t end)
{
	Verification result;
	const srd_decoder *const decoder =
		srd_decoder_get_by_id(candidate.protocol.toUtf8().constData());
	if (!decoder) {
		result.error = Commands::tr("The decoder %1 is not installed.")
			.arg(candidate.protocol);
		return result;
	}

	const QStringList unit_classes = UnitClasses.count(candidate.protocol) ?
		UnitClasses.at(candidate.protocol) : QStringList();
	for (const GSList *l = decoder->annotations; l; l = l->next) {
		const QString id = QString::fromUtf8(((const char *const *)l->data)[0]);
		const bool problem = id.contains("warning") || id.contains("-err") ||
			id.contains("error");
		result.problem_class.push_back(problem);
		// Without a list, every annotation that is not a problem counts.
		result.unit_class.push_back(unit_classes.isEmpty() ? !problem :
			unit_classes.contains(id));
	}

	GHashTable *const options = g_hash_table_new_full(g_str_hash, g_str_equal,
		g_free, (GDestroyNotify)g_variant_unref);
	for (auto it = candidate.options.begin(); it != candidate.options.end(); ++it)
		for (const GSList *l = decoder->options; l; l = l->next) {
			const srd_decoder_option *const option =
				(const srd_decoder_option*)l->data;
			if (it.key() != option->id)
				continue;
			GVariant *const value = option_value(option,
				QJsonValue::fromVariant(it.value()));
			if (value)
				g_hash_table_insert(options, g_strdup(option->id),
					g_variant_ref_sink(value));
		}

	srd_session *session = nullptr;
	srd_session_new(&session);
	srd_decoder_inst *const instance = srd_inst_new(session, decoder->id,
		options);
	g_hash_table_destroy(options);
	if (!instance) {
		srd_session_destroy(session);
		result.error = Commands::tr("The decoder %1 could not be started.")
			.arg(candidate.protocol);
		return result;
	}

	GHashTable *const channels = g_hash_table_new_full(g_str_hash,
		g_str_equal, g_free, (GDestroyNotify)g_variant_unref);
	for (const auto &entry : candidate.channels) {
		const auto bit = bits.find(entry.second);
		if (bit != bits.end())
			g_hash_table_insert(channels, g_strdup(entry.first.toUtf8().constData()),
				g_variant_ref_sink(g_variant_new_int32(bit->second)));
	}
	srd_inst_channel_set_all(instance, channels);
	g_hash_table_destroy(channels);

	srd_session_metadata_set(session, SRD_CONF_SAMPLERATE,
		g_variant_new_uint64((uint64_t)samplerate));
	srd_pd_output_callback_add(session, SRD_OUTPUT_ANN, count_annotation,
		&result);

	if (srd_session_start(session) != SRD_OK) {
		srd_session_destroy(session);
		result.error = Commands::tr("The decoder %1 could not be started.")
			.arg(candidate.protocol);
		return result;
	}

	const uint64_t unit_size = segment.unit_size();
	const uint64_t chunk = 1024 * 1024;
	vector<uint8_t> data(chunk * unit_size);
	for (uint64_t from = start; from < end; from += chunk) {
		const uint64_t to = std::min(end, from + chunk);
		segment.get_samples(from, to, data.data());
		if (srd_session_send(session, from - start, to - start, data.data(),
			(to - from) * unit_size, unit_size) != SRD_OK) {
			result.error = Commands::tr("The decoder %1 reported an error.")
				.arg(candidate.protocol);
			break;
		}
		result.samples = to - start;
	}

#if defined HAVE_SRD_SESSION_SEND_EOF && HAVE_SRD_SESSION_SEND_EOF
	(void)srd_session_send_eof(session);
#endif
	srd_session_destroy(session);
	result.ran = result.error.isEmpty();
	return result;
}

} // namespace
#endif

QJsonValue Commands::detect_protocols(const QJsonObject &parameters,
	CommandError &error)
{
	using data::protocoldetect::Candidate;
	using data::protocoldetect::ChannelEdges;

	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const Session &session = *capture->session;
	const double samplerate = session.get_samplerate();
	uint64_t start = 0, end = 0;
	if (!ms_range(parameters, samplerate, sample_count(session), start,
		end, error))
		return QJsonValue();
	const bool verify = parameters.value("verify").toBool(true);

	QStringList wanted;
	for (const QJsonValue entry : parameters.value("channels").toArray())
		wanted << entry.toString();

	QStringList logic_names, checked, notes;
	bool truncated = false;
	vector<ChannelEdges> lines;
	map<QString, int> bits;
	shared_ptr<data::LogicSegment> segment;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		if (base->type() != data::SignalBase::LogicChannel)
			continue;
		logic_names << base->name();
		if (wanted.isEmpty() ? !base->enabled() : !wanted.contains(base->name()))
			continue;
		checked << base->name();

		const shared_ptr<data::Logic> logic = base->logic_data();
		if (!logic || logic->logic_segments().empty())
			continue;
		segment = logic->logic_segments().front();
		bits[base->name()] = base->logic_bit_index();

		const data::logicanalysis::EdgeList list = data::logicanalysis::edge_list(
			*segment, base->logic_bit_index(), start, end, MaxPulses);
		if (!list.valid)
			continue;
		truncated = truncated || list.truncated;
		ChannelEdges line;
		line.name = base->name();
		line.initial = list.initial_level;
		line.edges = list.edges;
		line.start = list.start;
		line.end = list.end;
		lines.push_back(line);
	}

	for (const QString &name : wanted)
		if (!logic_names.contains(name)) {
			fail(error, ErrorInvalidRequest, tr("channels: there is no logic "
				"channel \"%1\"; the logic channels are %2.").arg(name,
					logic_names.join(", ")));
			return QJsonValue();
		}

	// One range for all channels: the shortest, when a busy channel had
	// more edges than are looked at.
	uint64_t range_start = 0, range_end = 0;
	if (!lines.empty()) {
		range_start = lines.front().start;
		range_end = lines.front().end;
		for (const ChannelEdges &line : lines)
			range_end = std::min(range_end, line.end);
		if (truncated)
			notes << tr("A channel has more than %1 edges in the range; only "
				"the first %2 ms were looked at.").arg(MaxPulses)
				.arg((range_end - range_start) * 1000.0 / samplerate);
		for (ChannelEdges &line : lines) {
			line.edges.erase(std::lower_bound(line.edges.begin(),
				line.edges.end(), range_end), line.edges.end());
			line.end = range_end;
		}
	}

	vector<Candidate> candidates =
		data::protocoldetect::detect_all(lines, samplerate);

	// UART, from the same guess analyze_channels makes.
	for (const ChannelEdges &line : lines) {
		// Idle level as analyze_channels finds it: the level held longest.
		uint64_t high = 0, from = line.start;
		bool level = line.initial;
		for (const uint64_t edge : line.edges) {
			if (level)
				high += edge - from;
			from = edge;
			level = !level;
		}
		if (level)
			high += line.end - from;
		const bool idle_high = 2 * high >= line.end - line.start;
		// A UART never repeats with one period; a clock can look like one.
		const vector<uint64_t> widths = line.widths();
		if (!line.edges.empty() && periodic(widths, line.edges.front() - line.start,
				line.end - line.edges.back()))
			continue;
		const QJsonObject guess = uart_guess(widths, samplerate, idle_high);
		if (guess.isEmpty())
			continue;
		Candidate candidate;
		candidate.protocol = "uart";
		const double error_percent = guess.value("error_percent").toDouble();
		candidate.score = 0.8 - std::min(0.3, error_percent / 10);
		candidate.channels["rx"] = line.name;
		candidate.options["baudrate"] = (qlonglong)guess.value("baud").toDouble();
		if (guess.value("idle").toString() == "low")
			candidate.options["invert_rx"] = "yes";
		candidate.evidence = tr("%1 baud (bit time off by %2 %), idle %3; "
			"nearly all pulses are whole numbers of bits; whether the channel "
			"is RX or TX cannot be told").arg((qlonglong)std::llround(
				guess.value("baud").toDouble()))
			.arg(error_percent).arg(guess.value("idle").toString());
		candidates.push_back(candidate);
	}
	std::stable_sort(candidates.begin(), candidates.end(),
		[](const Candidate &a, const Candidate &b) { return a.score > b.score; });

	QJsonArray found;
	int dropped = 0;
	for (const Candidate &candidate : candidates) {
		double confidence = candidate.score;
		QJsonValue verified;
#ifdef ENABLE_DECODE
		if (verify && segment && (range_end > range_start)) {
			// Decode where the candidate's channels are busiest, so that
			// traffic that starts late, such as a boot log, is checked.
			vector<uint64_t> edges;
			for (const auto &entry : candidate.channels)
				for (const ChannelEdges &line : lines)
					if (line.name == entry.second)
						edges.insert(edges.end(), line.edges.begin(),
							line.edges.end());
			std::sort(edges.begin(), edges.end());
			const uint64_t verify_start = data::protocoldetect::busiest_window(
				edges, range_start, range_end, VerifySamples);
			const uint64_t verify_end = std::min(range_end,
				verify_start + VerifySamples);

			const Verification check = verify_candidate(candidate, *segment,
				bits, samplerate, verify_start, verify_end);
			QJsonObject result;
			if (check.ran) {
				result["annotations"] = (double)check.annotations;
				result["warnings"] = (double)check.problems;
				result["units"] = (double)check.units;
				result["samples_checked"] = (double)check.samples;
				result["start_ms"] = verify_start * 1000.0 / samplerate;
				result["end_ms"] = verify_end * 1000.0 / samplerate;
				result["whole_range"] = (verify_start == range_start) &&
					(verify_end == range_end);
				confidence = data::protocoldetect::checked_confidence(
					candidate.score, check.units, check.problems);
			} else
				result["error"] = check.error;
			verified = result;
		}
#endif
		confidence = std::round(confidence * 100) / 100;
		if (confidence < 0.3) {
			dropped++;
			continue;
		}

		QJsonObject channels;
		for (const auto &entry : candidate.channels)
			channels[entry.first] = entry.second;
		const QJsonObject options = QJsonObject::fromVariantMap(candidate.options);

		QJsonObject entry;
		entry["protocol"] = candidate.protocol;
		entry["confidence"] = confidence;
		entry["channels"] = channels;
		entry["evidence"] = candidate.evidence;
		entry["add_decoder"] = QJsonObject({{"decoder", candidate.protocol},
			{"channels", channels}, {"options", options}});
		entry["verified"] = verified;
		found.append(entry);
	}

	// One line carries one protocol: a UART guessed by pulse widths alone on
	// a line of another protocol found, such as the clock or data line of
	// SPI, whose clock explains the widths, is left out.
	{
		std::map<QString, QString> taken;   // channel -> protocol using it
		for (const QJsonValue value : found) {
			const QJsonObject entry = value.toObject();
			if (entry.value("protocol").toString() != "uart")
				for (const QJsonValue channel : entry.value("channels").toObject())
					taken[channel.toString()] = entry.value("protocol").toString();
		}
		QJsonArray kept;
		QStringList explained_by;
		for (const QJsonValue value : found) {
			const QJsonObject entry = value.toObject();
			QString other;
			if (entry.value("protocol").toString() == "uart")
				for (const QJsonValue channel : entry.value("channels").toObject())
					if (taken.count(channel.toString()))
						other = taken[channel.toString()];
			if (other.isEmpty())
				kept.append(entry);
			else if (!explained_by.contains(other))
				explained_by << other;
		}
		found = kept;
		for (const QString &protocol : explained_by)
			notes << tr("UART candidates on lines of the %1 bus found were left "
				"out.").arg(protocol);
	}

	// Best first, after the checks.
	QJsonArray sorted;
	{
		vector<QJsonObject> entries;
		for (const QJsonValue value : found)
			entries.push_back(value.toObject());
		std::stable_sort(entries.begin(), entries.end(),
			[](const QJsonObject &a, const QJsonObject &b) {
				return a.value("confidence").toDouble() >
					b.value("confidence").toDouble(); });
		for (const QJsonObject &value : entries)
			sorted.append(value);
	}

	if (dropped > 0)
		notes << ((dropped == 1) ? tr("1 candidate was left out because "
			"decoding did not bear it out.") : tr("%1 candidates were left out "
			"because decoding did not bear them out.").arg(dropped));
	capture->detected = sorted;
	{
		// The range looked at: that of the edges, or the one asked for
		// when no channel had data.
		uint64_t covered_start = range_start, covered_end = range_end;
		if (lines.empty()) {
			covered_start = start;
			covered_end = segment ? std::min(end, segment->get_sample_count()) :
				start;
		}
#ifdef ENABLE_DECODE
		const bool checked_by_decoding = verify;
#else
		const bool checked_by_decoding = false;
#endif
		capture->detection = QJsonObject({
			{"channels", QJsonArray::fromStringList(checked)},
			{"start_ms", covered_start * 1000.0 / samplerate},
			{"end_ms", covered_end * 1000.0 / samplerate},
			{"verified", checked_by_decoding}});
	}
	if (sorted.isEmpty())
		notes << tr("No protocol fits: UART, I2C, SPI, 1-Wire and CAN were "
			"looked for. analyze_channels shows the activity of each channel.");

	QJsonObject result;
	result["candidates"] = sorted;
	result["channels_checked"] = QJsonArray::fromStringList(checked);
	result["samplerate"] = samplerate;
	result["start_ms"] = range_start * 1000.0 / samplerate;
	result["end_ms"] = range_end * 1000.0 / samplerate;
	result["notes"] = QJsonArray::fromStringList(notes);
	return result;
}

/// Edges measure looks at per channel, at most.
static const size_t MeasureEdges = 1000000;
/// Analog samples measure reads per channel, at most.
static const uint64_t MeasureAnalogSamples = 10000000;

/// Count, min, max, mean and standard deviation of widths, in us.
static QJsonObject width_statistics(const vector<uint64_t> &widths,
	double samplerate)
{
	QJsonObject result;
	result["count"] = (double)widths.size();
	if (widths.empty())
		return result;
	double sum = 0, squares = 0;
	uint64_t shortest = widths.front(), longest = widths.front();
	for (const uint64_t width : widths) {
		sum += width;
		squares += (double)width * width;
		shortest = std::min(shortest, width);
		longest = std::max(longest, width);
	}
	const double n = widths.size();
	const double mean = sum / n;
	const double variance = std::max(0.0, squares / n - mean * mean);
	const double us = 1e6 / samplerate;
	result["min"] = shortest * us;
	result["max"] = longest * us;
	result["mean"] = mean * us;
	result["stddev"] = std::sqrt(variance) * us;
	return result;
}

QJsonValue Commands::measure(const QJsonObject &parameters, CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	// The rate of the data, as analyze_channels and detect_protocols use.
	const Session &session = *capture->session;
	const double samplerate = session.get_samplerate();
	uint64_t start = 0, end = 0;
	if (!ms_range(parameters, samplerate, sample_count(session), start,
		end, error))
		return QJsonValue();

	if (parameters.contains("min_pulse_ns") &&
		(parameters.value("min_pulse_ns").toDouble() <= 0)) {
		fail(error, ErrorInvalidRequest,
			tr("min_pulse_ns: the value must be greater than 0."));
		return QJsonValue();
	}
	const uint64_t glitch_samples = parameters.contains("min_pulse_ns") ?
		(uint64_t)std::ceil(parameters.value("min_pulse_ns").toDouble() *
			samplerate / 1e9) : 2;

	QStringList wanted, names;
	for (const QJsonValue entry : parameters.value("channels").toArray())
		wanted << entry.toString();
	const QString reference_name = parameters.value("reference_channel").toString();

	vector<shared_ptr<data::SignalBase>> chosen;
	shared_ptr<data::SignalBase> reference;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		if (!is_capture_channel(*base))
			continue;
		names << base->name();
		if ((base->name() == reference_name) &&
			(base->type() == data::SignalBase::LogicChannel))
			reference = base;
		if (wanted.isEmpty() ? base->enabled() : wanted.contains(base->name()))
			chosen.push_back(base);
	}
	for (const QString &name : wanted)
		if (!names.contains(name)) {
			fail(error, ErrorInvalidRequest, tr("channels: there is no channel "
				"\"%1\"; the channels are %2.").arg(name, names.join(", ")));
			return QJsonValue();
		}
	if (!reference_name.isEmpty() && !reference) {
		fail(error, ErrorInvalidRequest, tr("reference_channel: there is no "
			"logic channel \"%1\".").arg(reference_name));
		return QJsonValue();
	}
	const QString reference_edge = parameters.value("reference_edge").toString("both");
	if (parameters.contains("reference_edge") && reference_name.isEmpty()) {
		fail(error, ErrorInvalidRequest, tr("reference_edge: only allowed with "
			"reference_channel."));
		return QJsonValue();
	}
	if ((reference_edge != "rising") && (reference_edge != "falling") &&
		(reference_edge != "both")) {
		fail(error, ErrorInvalidRequest, tr("reference_edge: \"%1\" is not "
			"allowed; allowed are rising, falling, both.").arg(reference_edge));
		return QJsonValue();
	}

	const auto edges_of = [&](const data::SignalBase &base) {
		data::logicanalysis::EdgeList list = {false, false, 0, 0, false, {}};
		const shared_ptr<data::Logic> logic = base.logic_data();
		if (logic && !logic->logic_segments().empty())
			list = data::logicanalysis::edge_list(
				*logic->logic_segments().front(), base.logic_bit_index(),
				start, end, MeasureEdges);
		return list;
	};

	data::logicanalysis::EdgeList reference_edges = {false, false, 0, 0, false, {}};
	if (reference)
		reference_edges = edges_of(*reference);
	// Only the rising or the falling edges: each edge flips the level, so
	// edge k rises if the level before it, initial_level after k flips, is
	// low.
	if (reference_edge != "both") {
		vector<uint64_t> kept;
		for (size_t k = 0; k < reference_edges.edges.size(); k++) {
			const bool low_before = (reference_edges.initial_level == (k % 2 == 1));
			if (low_before == (reference_edge == "rising"))
				kept.push_back(reference_edges.edges[k]);
		}
		reference_edges.edges = kept;
	}

	const double us = 1e6 / samplerate;
	QJsonArray channels;
	for (const shared_ptr<data::SignalBase> &base : chosen) {
		QJsonObject entry;
		entry["channel"] = base->name();

		if (base->type() == data::SignalBase::AnalogChannel) {
			entry["type"] = "analog";
			const shared_ptr<data::Analog> analog = base->analog_data();
			if (!analog || analog->analog_segments().empty()) {
				entry["valid"] = false;
				channels.append(entry);
				continue;
			}
			const shared_ptr<data::AnalogSegment> segment =
				analog->analog_segments().front();
			const uint64_t count = segment->get_sample_count();
			const uint64_t from = std::min(start, count);
			const uint64_t to = std::min({end, count, from + MeasureAnalogSamples});
			vector<float> samples(to - from);
			if (!samples.empty())
				segment->get_samples(from, to, samples.data());
			const data::analogmeasure::Measurements m =
				data::analogmeasure::measure(samples.data(), samples.size(),
					samplerate);
			entry["valid"] = m.valid;
			entry["samples"] = (double)samples.size();
			entry["truncated"] = (to < std::min(end, count));
			if (m.valid) {
				entry["unit"] = "V";
				entry["min"] = m.v_min;
				entry["max"] = m.v_max;
				entry["peak_to_peak"] = m.v_peak_to_peak;
				entry["mean"] = m.v_mean;
				entry["rms"] = m.v_rms;
				// As for logic channels: frequency and period only for a
				// signal that repeats.
				const bool repeats = m.has_period && m.periodic;
				entry["periodic"] = repeats;
				entry["frequency_hz"] = repeats ? QJsonValue(m.frequency) :
					QJsonValue();
				entry["period_us"] = repeats ? QJsonValue(m.period * 1e6) :
					QJsonValue();
			}
			channels.append(entry);
			continue;
		}

		entry["type"] = "logic";
		const data::logicanalysis::EdgeList list = edges_of(*base);
		entry["valid"] = list.valid;
		if (!list.valid) {
			channels.append(entry);
			continue;
		}

		uint64_t rising = 0, falling = 0, high = 0, glitches = 0;
		uint64_t first_rise = 0, last_rise = 0;
		vector<uint64_t> highs, lows;
		vector<uint64_t> widths; ///< The complete pulses in order.
		bool level = list.initial_level;
		uint64_t from = list.start;
		for (size_t i = 0; i < list.edges.size(); i++) {
			const uint64_t edge = list.edges[i];
			if (level)
				high += edge - from;
			if (i > 0) {
				(level ? highs : lows).push_back(edge - from);
				widths.push_back(edge - from);
				if (edge - from < glitch_samples)
					glitches++;
			}
			level = !level;
			if (level) {
				if (rising == 0)
					first_rise = edge;
				last_rise = edge;
				rising++;
			} else
				falling++;
			from = edge;
		}
		if (level)
			high += list.end - from;

		entry["edges"] = QJsonObject({{"rising", (double)rising},
			{"falling", (double)falling}});
		entry["high_fraction"] = (list.end > list.start) ?
			(double)high / (list.end - list.start) : 0.0;
		entry["high_us"] = width_statistics(highs, samplerate);
		entry["low_us"] = width_statistics(lows, samplerate);
		entry["glitches"] = (double)glitches;
		// Frequency, period and duty cycle mean something only for a signal
		// that repeats with one period; the mean edge rate of a UART would
		// read like a clock. The rule is that of analyze_channels.
		const bool repeats = !list.edges.empty() && periodic(widths,
			list.edges.front() - list.start,
			list.truncated ? 0 : list.end - list.edges.back());
		entry["periodic"] = repeats;
		if (repeats && (rising >= 2)) {
			const double period = (double)(last_rise - first_rise) / (rising - 1);
			entry["frequency_hz"] = samplerate / period;
			entry["period_us"] = period * us;
		} else {
			entry["frequency_hz"] = QJsonValue();
			entry["period_us"] = QJsonValue();
		}
		if (repeats && !highs.empty() && !lows.empty()) {
			const double mean_high = entry["high_us"].toObject().value("mean").toDouble();
			const double mean_low = entry["low_us"].toObject().value("mean").toDouble();
			entry["duty_cycle_percent"] = 100 * mean_high / (mean_high + mean_low);
		} else
			entry["duty_cycle_percent"] = QJsonValue();
		entry["truncated"] = list.truncated;

		if (reference && (reference != base)) {
			vector<uint64_t> delays;
			for (const uint64_t edge : reference_edges.edges) {
				const auto next = std::lower_bound(list.edges.begin(),
					list.edges.end(), edge);
				if (next != list.edges.end())
					delays.push_back(*next - edge);
			}
			QJsonObject delay = width_statistics(delays, samplerate);
			delay["reference_channel"] = reference->name();
			delay["reference_edge"] = reference_edge;
			entry["delay_from_reference_us"] = delay;
		}
		channels.append(entry);
	}

	QJsonObject result;
	result["channels"] = channels;
	result["samplerate"] = samplerate;
	result["start_ms"] = start * 1000.0 / samplerate;
	result["end_ms"] = (end == std::numeric_limits<uint64_t>::max()) ?
		QJsonValue(sample_count(session) * 1000.0 / samplerate) :
		QJsonValue(end * 1000.0 / samplerate);
	return result;
}

QJsonValue Commands::find_pattern(const QJsonObject &parameters,
	CommandError &error)
{
	using data::logicanalysis::PatternCondition;

	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const Session &session = *capture->session;
	const double samplerate = session.get_samplerate();
	uint64_t start = 0, end = 0, offset = 0, limit = 0;
	if (!ms_range(parameters, samplerate, sample_count(session), start,
		end, error) ||
		!read_paging(parameters, 100, 10000, offset, limit, error))
		return QJsonValue();

	const QJsonObject conditions = parameters.value("conditions").toObject();
	if (conditions.isEmpty()) {
		fail(error, ErrorInvalidRequest, tr("conditions: give at least one "
			"channel with low, high, rising, falling or edge."));
		return QJsonValue();
	}

	static const map<QString, PatternCondition> kinds = {
		{"low", PatternCondition::Low}, {"high", PatternCondition::High},
		{"rising", PatternCondition::Rising},
		{"falling", PatternCondition::Falling},
		{"edge", PatternCondition::Either}};

	data::logicanalysis::Pattern pattern;
	QStringList logic_names;
	shared_ptr<data::LogicSegment> segment;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		if (base->type() != data::SignalBase::LogicChannel)
			continue;
		logic_names << base->name();
		if (!segment && base->logic_data() &&
			!base->logic_data()->logic_segments().empty())
			segment = base->logic_data()->logic_segments().front();
	}
	for (const QString &name : conditions.keys()) {
		if (!logic_names.contains(name)) {
			fail(error, ErrorInvalidRequest, tr("conditions: there is no logic "
				"channel \"%1\"; the logic channels are %2.").arg(name,
					logic_names.join(", ")));
			return QJsonValue();
		}
		const auto kind = kinds.find(conditions.value(name).toString());
		if (kind == kinds.end()) {
			fail(error, ErrorInvalidRequest, tr("conditions: \"%1\" for %2 is "
				"not one of low, high, rising, falling, edge.").arg(
					conditions.value(name).toString(), name));
			return QJsonValue();
		}
		for (const shared_ptr<data::SignalBase> &base : session.signalbases())
			if ((base->type() == data::SignalBase::LogicChannel) &&
				(base->name() == name))
				pattern[base->logic_bit_index()] = kind->second;
	}

	data::logicanalysis::PatternStarts found = {0, {}};
	if (segment)
		found = data::logicanalysis::find_pattern_starts(*segment, pattern,
			start, end, limit);

	QJsonArray matches;
	for (const uint64_t sample : found.starts)
		matches.append(QJsonObject({{"sample", (double)sample},
			{"time_ms", sample * 1000.0 / samplerate}}));

	QJsonObject result;
	result["matches"] = matches;
	result["total"] = (double)found.total;
	return result;
}

QJsonValue Commands::summarize_capture(const QJsonObject &parameters,
	CommandError &error)
{
	Capture *const capture = find_capture(parameters, error);
	if (!capture)
		return QJsonValue();

	const double max_chars = parameters.value("max_chars").toDouble(4000);
	if ((max_chars < 500) || (max_chars > 20000)) {
		fail(error, ErrorInvalidRequest,
			tr("max_chars: the value must be between 500 and 20000."));
		return QJsonValue();
	}

	const int id = parameters.value("capture_id").toInt();
	const Session &session = *capture->session;
	const double samplerate = session.get_samplerate();
	const QJsonObject info = describe(id, *capture);
	const uint64_t samples = (uint64_t)info.value("samples").toDouble();

	// Numbers (durations, and those of logic channels): whole from 1000 on, else to 4 significant
	// digits; never with an exponent.
	const auto rounded = [](double value) {
		if (std::fabs(value) >= 1000)
			return QString::number((qlonglong)std::llround(value));
		return QString::number(value, 'g', 4);
	};

	// Header.
	QStringList header;
	header << QString("Capture %1: %2, mode %3, %4").arg(id)
		.arg(info.value("device").toString(), info.value("mode").toString(),
			info.value("state").toString());
	if (!info.value("end_reason").toString().isEmpty())
		header.last() += QString(" (%1)").arg(info.value("end_reason").toString());
	header << QString("%1 samples at %2 Hz, %3 ms").arg(samples)
		.arg(samplerate, 0, 'f', 0)
		.arg(rounded(samplerate > 0 ? samples * 1000.0 / samplerate : 0));
	if (info.contains("trigger_state")) {
		const QString state = info.value("trigger_state").toString();
		QString trigger = "Trigger: " + ((state == "armed") ?
			QString("armed, waiting") : (state == "triggered") ?
			QString("fired") : (state == "not_triggered") ?
			QString("did not fire") : state);
		if (info.value("trigger_time_ms").isDouble())
			trigger += QString(" at %1 ms").arg(
				rounded(info.value("trigger_time_ms").toDouble()));
		if (info.contains("trigger_note"))
			trigger += ". " + info.value("trigger_note").toString();
		header << trigger;
	}
	if (info.contains("error"))
		header << "Error: " + info.value("error").toString();
	if (!info.value("saved_path").isNull())
		header << "Saved as " + info.value("saved_path").toString();

	// Channels: timing from measure, activity as analyze_channels gives it.
	map<QString, QJsonObject> measured_channels;
	for (const QJsonValue value : measure({{"capture_id", id}}, error)
		.toObject().value("channels").toArray())
		measured_channels[value.toObject().value("channel").toString()] =
			value.toObject();
	if (!error.error_class.isEmpty())
		return QJsonValue();

	// Periodic as measure decides it, with a frequency to show.
	const auto periodic_timing = [](const QJsonObject &measured) {
		return measured.value("periodic").toBool() &&
			measured.value("frequency_hz").isDouble();
	};

	// "1 warning", "2 warnings".
	const auto counted = [](double count, const QString &noun) {
		const QString plural = noun.endsWith("ch") ? "es" : "s";
		return QString("%1 %2%3").arg(count).arg(noun)
			.arg(count == 1 ? QString() : plural);
	};
	// A duty cycle in whole percent, but one between 99 and 100 or 0 and 1
	// to a tenth, so that it does not read as a constant level.
	const auto duty = [](double percent) {
		if ((percent > 99.5) && (percent < 100))
			return QString::number(std::min(99.9, std::round(percent * 10) / 10));
		if ((percent > 0) && (percent < 0.5))
			return QString::number(std::max(0.1, std::round(percent * 10) / 10));
		return QString::number(std::round(percent));
	};
	// Channels a verified detection over the whole capture looked at, and
	// those it found a UART on: there a UART guess by pulse widths alone is
	// not repeated.
	QStringList verified_channels, uart_channels;
	{
		const QJsonObject &detection = capture->detection;
		const double length_ms = sample_count(session) * 1000.0 / samplerate;
		if (detection.value("verified").toBool() &&
			(detection.value("start_ms").toDouble() <= 0) &&
			(detection.value("end_ms").toDouble() >= length_ms - 1000.0 / samplerate))
			for (const QJsonValue channel : detection.value("channels").toArray())
				verified_channels << channel.toString();
		for (const QJsonValue value : capture->detected) {
			const QJsonObject candidate = value.toObject();
			if (candidate.value("protocol").toString() == "uart")
				for (const QJsonValue channel : candidate.value("channels").toObject())
					uart_channels << channel.toString();
		}
	}
	// Channels that the I2C, SPI, 1-Wire and CAN detectors find a bus on,
	// without decoding: a UART guess by pulse widths alone is not made
	// there, as detect_protocols leaves out UART candidates on such lines.
	QStringList bus_channels;
	{
		vector<data::protocoldetect::ChannelEdges> lines;
		uint64_t common_end = std::numeric_limits<uint64_t>::max();
		for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
			if (!base->enabled() || (base->type() != data::SignalBase::LogicChannel))
				continue;
			const shared_ptr<data::Logic> logic = base->logic_data();
			if (!logic || logic->logic_segments().empty())
				continue;
			const data::logicanalysis::EdgeList list =
				data::logicanalysis::edge_list(*logic->logic_segments().front(),
					base->logic_bit_index(), 0,
					std::numeric_limits<uint64_t>::max(), MaxPulses);
			if (!list.valid)
				continue;
			data::protocoldetect::ChannelEdges line;
			line.name = base->name();
			line.initial = list.initial_level;
			line.edges = list.edges;
			line.start = list.start;
			line.end = list.end;
			common_end = std::min(common_end, line.end);
			lines.push_back(line);
		}
		// One range for all, as in detect_protocols.
		for (data::protocoldetect::ChannelEdges &line : lines) {
			line.edges.erase(std::lower_bound(line.edges.begin(),
				line.edges.end(), common_end), line.edges.end());
			line.end = common_end;
		}
		for (const data::protocoldetect::Candidate &candidate :
			data::protocoldetect::detect_all(lines, samplerate))
			for (const auto &entry : candidate.channels)
				bus_channels << entry.second;
	}
	// Volts to 4 significant digits; rounding noise around zero, below a
	// millionth of the swing, as 0.
	const auto volts = [](double value, double swing) {
		if (std::fabs(value) < 1e-6 * swing)
			value = 0;
		return QString::number(value, 'g', 4);
	};

	QJsonArray channel_data;
	QStringList channel_lines, idle;
	// How much each line of channel_lines says, for shortening: the edges
	// of a logic channel, then analog lines, then the idle list.
	vector<double> channel_weight;
	for (const shared_ptr<data::SignalBase> &base : session.signalbases()) {
		if (!base->enabled() || !is_capture_channel(*base))
			continue;
		const QJsonObject measured = measured_channels[base->name()];
		if (base->type() == data::SignalBase::AnalogChannel) {
			channel_data.append(measured);
			if (measured.value("valid").toBool()) {
				const double swing = measured.value("peak_to_peak").toDouble();
				channel_lines << QString("%1: analog, %2 to %3 V, mean %4 V, RMS %5 V")
					.arg(base->name(),
						volts(measured.value("min").toDouble(), swing),
						volts(measured.value("max").toDouble(), swing),
						volts(measured.value("mean").toDouble(), swing),
						volts(measured.value("rms").toDouble(), swing));
			}
			if (channel_weight.size() < (size_t)channel_lines.size())
				channel_weight.push_back(0.5);
			continue;
		}

		QJsonObject activity = channel_activity(*base, 0,
			std::numeric_limits<uint64_t>::max(), samplerate);
		activity["measure"] = measured;
		channel_data.append(activity);
		// A channel with an edge or two is not active as analyze_channels
		// counts it, but it is not without edges either.
		const double edges = activity.value("edges").toDouble();
		if (edges == 0) {
			idle << base->name();
			continue;
		}
		QString line = QString("%1: %2, idle %3").arg(base->name(),
			counted(edges, "edge"), activity.value("idle_level").toString());
		const QJsonObject guess = activity.value("uart_guess").toObject();
		const bool uart_rejected = (verified_channels.contains(base->name()) &&
			!uart_channels.contains(base->name())) ||
			bus_channels.contains(base->name());
		if (periodic_timing(measured))
			line += QString(", periodic at %1 Hz, duty %2 %").arg(
				rounded(measured.value("frequency_hz").toDouble()),
				duty(measured.value("duty_cycle_percent").toDouble()));
		else if (!guess.isEmpty() && !uart_rejected)
			line += QString(", looks like a UART at %1 baud").arg(
				rounded(guess.value("baud").toDouble()));
		else if (activity.contains("min_pulse"))
			line += QString(", shortest pulse %1 us").arg(rounded(
				activity.value("min_pulse").toObject().value("us").toDouble()));
		if (measured.value("glitches").toDouble() > 0)
			line += ", " + counted(measured.value("glitches").toDouble(), "glitch");
		channel_lines << line;
		channel_weight.push_back(edges);
	}
	if (!idle.isEmpty()) {
		channel_lines << "No edges: " + idle.join(", ");
		channel_weight.push_back(-1);
	}

	// Protocols found by detect_protocols, and what its last call covered,
	// so that a reader can tell "not looked for" from "not found".
	QString protocol_header;
	QStringList protocol_lines;
	const QJsonObject &detection = capture->detection;
	if (detection.isEmpty())
		protocol_header = "Protocols: not detected yet (detect_protocols)";
	else {
		const bool verified = detection.value("verified").toBool();
		QStringList checked_channels, enabled_logic;
		for (const QJsonValue channel : detection.value("channels").toArray())
			checked_channels << channel.toString();
		for (const shared_ptr<data::SignalBase> &base : session.signalbases())
			if ((base->type() == data::SignalBase::LogicChannel) && base->enabled())
				enabled_logic << base->name();
		QStringList sorted_checked = checked_channels;
		sorted_checked.sort();
		enabled_logic.sort();
		const bool all_logic = !checked_channels.isEmpty() &&
			(sorted_checked == enabled_logic);
		protocol_header = QString("Protocols (detect_protocols, %1, %2, %3-%4 ms):")
			.arg(verified ? "verified" : "not verified",
				all_logic ? QString("all logic channels") :
				checked_channels.isEmpty() ? QString("no channels") :
					checked_channels.join(", "),
				QString::number(detection.value("start_ms").toDouble()),
				QString::number(detection.value("end_ms").toDouble()));
		if (capture->detected.isEmpty())
			protocol_header += " none found";
		for (const QJsonValue value : capture->detected) {
			const QJsonObject candidate = value.toObject();
			QStringList roles;
			const QJsonObject channels = candidate.value("channels").toObject();
			for (const QString &role : channels.keys())
				roles << role + " " + channels.value(role).toString();
			protocol_lines << QString("%1 (%2), confidence %3%4").arg(
				candidate.value("protocol").toString(), roles.join(", "))
				.arg(candidate.value("confidence").toDouble())
				.arg(verified ? QString() : QString(" (not verified)"));
		}
	}

	// Decoders.
	QJsonArray decoder_data;
	QStringList decoder_lines, decoder_text;
	// The same without the counts per class, for short summaries.
	QStringList decoder_compact;
#ifdef ENABLE_DECODE
	for (const auto &entry : capture->decoders) {
		data::DecodeSignal &signal = *entry.second;
		bool complete = false;
		CommandError wait_error;
		wait_for_decoder(*capture, entry.second, complete, wait_error);

		map<QString, uint64_t> classes;
		uint64_t annotations = 0, warnings = 0;
		for (const data::decode::Annotation *annotation : sorted_annotations(signal)) {
			annotations++;
			classes[annotation->ann_class_description()]++;
			const QString name = annotation->ann_class_name();
			if (name.contains("warning") || name.contains("-err") ||
				name.contains("error"))
				warnings++;
		}
		QStringList counts;
		QJsonObject class_counts;
		for (const auto &count : classes) {
			counts << QString("%1 %2").arg(count.first).arg(count.second);
			class_counts[count.first] = (double)count.second;
		}

		const QString name = capture->decoder_settings[entry.first]
			.value("decoder").toString();
		const QString decoder_line = QString("Decoder %1 (%2): %3, %4")
			.arg(entry.first).arg(name, counted(annotations, "annotation"),
				counted(warnings, "warning"));
		QString status;
		if (!wait_error.error_class.isEmpty())
			status = "; " + wait_error.message;
		else if (!complete)
			status = "; still decoding";
		decoder_lines << decoder_line + (counts.isEmpty() ? QString() :
			"; " + counts.join(", ")) + status;
		decoder_compact << decoder_line + status;

		QJsonObject data;
		data["decoder_id"] = entry.first;
		data["decoder"] = name;
		data["annotations"] = (double)annotations;
		data["warnings"] = (double)warnings;
		data["classes"] = class_counts;

		// Text output: the first and the last lines.
		if (!decoder_outputs(signal).empty()) {
			CommandError text_error;
			const QJsonObject head = get_decoder_text({{"capture_id", id},
				{"decoder_id", entry.first}, {"limit", 600}}, text_error).toObject();
			if (text_error.error_class.isEmpty()) {
				const double total = head.value("total_bytes").toDouble();
				QString first = head.value("text").toString();
				data["text_bytes"] = total;
				data["text_head"] = first;
				QString last;
				if (total > 1200) {
					const QJsonObject tail = get_decoder_text({{"capture_id", id},
						{"decoder_id", entry.first}, {"offset", total - 600},
						{"limit", 600}}, text_error).toObject();
					last = tail.value("text").toString();
					data["text_tail"] = last;
				}
				// No text block for a decoder whose outputs stayed empty.
				if (total > 0)
					decoder_text << QString("Decoder %1 text (%2 bytes), first part:")
						.arg(entry.first).arg(total) << first.trimmed();
				if (!last.isEmpty())
					decoder_text << "... last part:" << last.trimmed();
			}
		}
		decoder_data.append(data);
	}
#endif

	// Fit the text into max_chars: decoder text goes first, then channels,
	// then decoders, then protocols are cut to their first lines.
	const auto assemble = [&](const QStringList &channel_part,
		const QStringList &decoder_part, const QStringList &text_part,
		const QStringList &protocol_part, const QString &marker) {
		QStringList all = header;
		all << protocol_header << protocol_part;
		if (!decoder_part.isEmpty())
			all << decoder_part;
		if (!channel_part.isEmpty())
			all << "Channels:" << channel_part;
		if (!text_part.isEmpty())
			all << text_part;
		if (!marker.isEmpty())
			all << marker;
		return all.join("\n");
	};
	const auto first_lines = [](const QStringList &lines, int count,
		const QString &rest) {
		if (lines.size() <= count)
			return lines;
		QStringList kept = lines.mid(0, count);
		kept << QString("... and %1 more (%2)").arg(lines.size() - count).arg(rest);
		return kept;
	};

	QStringList cut;
	QStringList text_part = decoder_text, channel_part = channel_lines,
		decoder_part = decoder_lines, protocol_part = protocol_lines;
	QString text = assemble(channel_part, decoder_part, text_part, protocol_part,
		QString());
	const auto too_long = [&]() {
		return text.size() > max_chars;
	};
	if (too_long() && !text_part.isEmpty()) {
		// Keep as much of the text as fits, cut at a line where it can be;
		// drop it when little would be left.
		cut << "decoded text (get_decoder_text)";
		const QString marker = "[shortened: " + cut.join(", ") + "]";
		const QString without = assemble(channel_part, decoder_part,
			QStringList(), protocol_part, marker);
		const QString ellipsis = "\n...";
		// One line break joins the text to the part before it.
		const int room = (int)max_chars - without.size() - 1 - ellipsis.size();
		const QString joined = text_part.join("\n");
		text_part.clear();
		if (room >= 100) {
			QString kept = joined.left(room);
			const int line_end = kept.lastIndexOf('\n');
			if (line_end >= room / 2)
				kept.truncate(line_end);
			// No heading of a part without the part.
			const int last_line = kept.lastIndexOf('\n') + 1;
			if (kept.mid(last_line) == "... last part:" ||
				kept.mid(last_line).endsWith("first part:"))
				kept.truncate(std::max(0, last_line - 1));
			if (!kept.isEmpty() && kept.back().isHighSurrogate())
				kept.chop(1);
			text_part << kept + ellipsis;
		}
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			marker);
	}
	// Then the decoder lines lose their counts per class, which data
	// holds.
	if (too_long() && (decoder_compact != decoder_lines)) {
		decoder_lines = decoder_compact;
		decoder_part = decoder_lines;
		cut << "decoder class counts (data.decoders)";
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			"[shortened: " + cut.join(", ") + "]");
	}

	// The busiest channels stay, in their order.
	const auto busiest_lines = [&](int count) {
		vector<int> order(channel_lines.size());
		for (size_t i = 0; i < order.size(); i++)
			order[i] = (int)i;
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
			return channel_weight[a] > channel_weight[b]; });
		order.resize(count);
		std::sort(order.begin(), order.end());
		QStringList kept;
		for (const int i : order)
			kept << channel_lines[i];
		kept << QString("... and %1 more (analyze_channels)")
			.arg(channel_lines.size() - count);
		return kept;
	};
	// As many of them as fit: one fewer at a time.
	for (int count = channel_lines.size() - 1; too_long() && (count >= 1);
		count--) {
		channel_part = busiest_lines(count);
		if (cut.isEmpty() || !cut.last().startsWith("channels"))
			cut << "channels (analyze_channels)";
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			"[shortened: " + cut.join(", ") + "]");
	}
	for (int count = decoder_lines.size() / 2; too_long() && (count >= 1);
		count /= 2) {
		decoder_part = first_lines(decoder_lines, count, "get_decoder_rows");
		if (!cut.contains("decoders (get_decoder_rows)"))
			cut << "decoders (get_decoder_rows)";
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			"[shortened: " + cut.join(", ") + "]");
	}
	for (int count = protocol_lines.size() / 2; too_long() && (count >= 1);
		count /= 2) {
		protocol_part = first_lines(protocol_lines, count, "detect_protocols");
		if (!cut.contains("protocols (detect_protocols)"))
			cut << "protocols (detect_protocols)";
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			"[shortened: " + cut.join(", ") + "]");
	}
	if (!cut.isEmpty())
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			"[shortened: " + cut.join(", ") + "]");
	if (text.size() > max_chars) {
		// Cut the body, not the notes that say what is missing.
		cut << "the rest";
		const QString notes = "\n[cut at max_chars]\n[shortened: " +
			cut.join(", ") + "]";
		text = assemble(channel_part, decoder_part, text_part, protocol_part,
			QString()).left((int)max_chars - notes.size() + 1);
		// Between lines, so that no line is left cut.
		const int line_end = text.lastIndexOf('\n');
		text.truncate(line_end > 0 ? line_end : text.size() - 1);
		// Nor a heading without what it heads.
		if (text.endsWith("\nChannels:"))
			text.chop(QString("\nChannels:").size());
		if (!text.isEmpty() && text.back().isHighSurrogate())
			text.chop(1);
		text += notes;
	}

	QJsonObject data;
	data["capture"] = info;
	data["channels"] = channel_data;
	data["decoders"] = decoder_data;
	data["protocols"] = capture->detected;
	data["protocol_detection"] = capture->detection.isEmpty() ? QJsonValue() :
		QJsonValue(capture->detection);

	QJsonObject result;
	result["text"] = text;
	result["data"] = data;
	result["shortened"] = QJsonArray::fromStringList(cut);
	return result;
}

} // namespace automation
} // namespace pv
