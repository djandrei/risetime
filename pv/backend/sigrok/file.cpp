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

#include "config.h"

#include "internal.hpp"

#include <cassert>

#include <boost/filesystem.hpp>

#include <QDebug>
#include <QSettings>
#include <QString>

#include <pv/globalsettings.hpp>

using std::dynamic_pointer_cast;
using std::ifstream;
using std::ios;
using std::ios_base;
using std::map;
using std::out_of_range;
using std::pair;
using std::shared_ptr;
using std::streamsize;
using std::string;
using std::vector;

namespace pv {
namespace backend {
namespace sigrok {

static vector<FormatOption> convert_options(
	const map<string, shared_ptr<::sigrok::Option>> &options)
{
	vector<FormatOption> result;

	for (const pair<const string, shared_ptr<::sigrok::Option>> &o : options) {
		const shared_ptr<::sigrok::Option> &opt = o.second;
		assert(opt);
		result.push_back({opt->id(), opt->name(), opt->description(),
			opt->default_value(), opt->values()});
	}

	return result;
}

static map<string, Glib::VariantBase> parse_user_options(
	const vector<string> &user_spec,
	map<string, shared_ptr<::sigrok::Option>> fmt_opts)
{
	map<string, Glib::VariantBase> result;

	for (auto &entry : user_spec) {
		string key, val;
		size_t pos = entry.find("=");
		if (pos == std::string::npos) {
			key = entry;
			val = "";
		} else {
			key = entry.substr(0, pos);
			val = entry.substr(pos + 1);
		}

		auto found = fmt_opts.find(key);
		if (found == fmt_opts.end()) {
			qCritical() << "Supplied input option" << QString::fromStdString(key) <<
				"is not a valid option for this input module, it will be ignored!";
			continue;
		}

		shared_ptr<::sigrok::Option> opt = found->second;
		result[key] = opt->parse_string(val);
	}

	return result;
}

File::File(SigrokBackend *backend, const string &file_name) :
	SigrokDevice(backend),
	file_name_(file_name)
{
}

string File::full_name() const
{
	return file_name_;
}

string File::display_name(const DeviceManager&) const
{
	return boost::filesystem::path(file_name_).filename().string();
}

string File::driver_name() const
{
	return string();
}

string File::file_name() const
{
	return file_name_;
}

SessionFile::SessionFile(SigrokBackend *backend, const string &file_name) :
	File(backend, file_name)
{
}

DeviceKind SessionFile::kind() const
{
	return DeviceKind::SessionFile;
}

void SessionFile::open()
{
	if (session_)
		close();

	try {
		session_ = backend_->context()->load_session(file_name_);
		device_ = session_->devices()[0];
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}

	reset_channels();
	attach_session();
}

void SessionFile::close()
{
	if (session_)
		session_->remove_devices();
}

const streamsize InputFile::BufferSize = (4 * 1024 * 1024);

InputFile::InputFile(SigrokBackend *backend, const string &file_name,
	shared_ptr<::sigrok::InputFormat> format,
	const map<string, Glib::VariantBase> &options) :
	File(backend, file_name),
	format_(format),
	options_(options),
	f(nullptr),
	interrupt_(false)
{
}

InputFile::InputFile(SigrokBackend *backend, QSettings &settings) :
	File(backend, ""),
	f(nullptr),
	interrupt_(false)
{
	file_name_ = settings.value("filename").toString().toStdString();

	QString format_name = settings.value("format").toString();

	const map<string, shared_ptr<::sigrok::InputFormat> > formats =
		backend->context()->input_formats();

	try {
		format_ = formats.at(format_name.toStdString());

		int options = settings.value("options").toInt();

		for (int i = 0; i < options; i++) {
			settings.beginGroup("option" + QString::number(i));
			QString name = settings.value("name").toString();
			options_[name.toStdString()] = GlobalSettings::restore_variantbase(settings);
			settings.endGroup();
		}

	} catch (out_of_range&) {
		qWarning() << "Could not find input format" << format_name <<
			"needed to restore session input file";
	}
}

DeviceKind InputFile::kind() const
{
	return DeviceKind::InputFile;
}

void InputFile::save_meta_to_settings(QSettings &settings)
{
	settings.setValue("filename", QString::fromStdString(file_name_));

	settings.setValue("format", QString::fromStdString(format_->name()));

	settings.setValue("options", (int)options_.size());

	int i = 0;
	for (const pair<const string, Glib::VariantBase>& option : options_) {
		settings.beginGroup("option" + QString::number(i));
		settings.setValue("name", QString::fromStdString(option.first));
		GlobalSettings::store_variantbase(settings, option.second);
		settings.endGroup();
		i++;
	}
}

void InputFile::open()
{
	if (session_)
		close();
	else
		session_ = backend_->context()->create_session();

	if (!format_)
		return;

	try {
		input_ = format_->create_input(options_);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}

	if (!input_)
		throw QString("Failed to create input");

	f = new ifstream(file_name_, ios::binary);

	vector<char> buffer(BufferSize);

	f->read(buffer.data(), BufferSize);
	const streamsize size = f->gcount();

	if (size == 0)
		throw QString("Failed to read file");

	try {
		input_->send(buffer.data(), size);
		device_ = input_->device();
		session_->add_device(device_);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}

	reset_channels();
	attach_session();
}

void InputFile::close()
{
	if (session_)
		session_->remove_devices();
}

void InputFile::start()
{
}

void InputFile::run()
{
	if (!input_)
		return;

	try {
		if (!f) {
			f = new ifstream(file_name_, ios::binary);
			input_->reset();
		}

		vector<char> buffer(BufferSize);

		interrupt_ = false;
		while (!interrupt_ && !f->eof()) {
			f->read(buffer.data(), BufferSize);
			const streamsize size = f->gcount();
			if (size == 0)
				break;

			input_->send(buffer.data(), size);

			if (size != BufferSize)
				break;
		}

		input_->end();
	} catch (::sigrok::Error &e) {
		delete f;
		f = nullptr;
		throw Error(e.what());
	}

	delete f;
	f = nullptr;
}

void InputFile::stop()
{
	interrupt_ = true;
}

SigrokInputFormat::SigrokInputFormat(shared_ptr<::sigrok::InputFormat> format) :
	format_(format)
{
}

shared_ptr<::sigrok::InputFormat> SigrokInputFormat::sr_format() const
{
	return format_;
}

string SigrokInputFormat::name() const
{
	return format_->name();
}

string SigrokInputFormat::description() const
{
	return format_->description();
}

vector<string> SigrokInputFormat::extensions() const
{
	return format_->extensions();
}

vector<FormatOption> SigrokInputFormat::options() const
{
	return convert_options(format_->options());
}

map<string, Glib::VariantBase> SigrokInputFormat::parse_options(
	const vector<string> &user_spec) const
{
	return parse_user_options(user_spec, format_->options());
}

SigrokOutputFormat::SigrokOutputFormat(shared_ptr<::sigrok::OutputFormat> format) :
	format_(format)
{
}

shared_ptr<::sigrok::OutputFormat> SigrokOutputFormat::sr_format() const
{
	return format_;
}

string SigrokOutputFormat::name() const
{
	return format_->name();
}

string SigrokOutputFormat::description() const
{
	return format_->description();
}

vector<string> SigrokOutputFormat::extensions() const
{
	return format_->extensions();
}

vector<FormatOption> SigrokOutputFormat::options() const
{
	return convert_options(format_->options());
}

map<string, Glib::VariantBase> SigrokOutputFormat::parse_options(
	const vector<string> &user_spec) const
{
	return parse_user_options(user_spec, format_->options());
}

SigrokFileWriter::SigrokFileWriter(shared_ptr<::sigrok::Context> context,
	shared_ptr<::sigrok::OutputFormat> format, const string &file_name,
	shared_ptr<::sigrok::Device> device,
	const map<string, Glib::VariantBase> &options,
	uint64_t samplerate, const Glib::DateTime &start_time) :
	context_(context)
{
	try {
		if (!format->test_flag(::sigrok::OutputFlag::INTERNAL_IO_HANDLING)) {
			output_stream_.open(file_name, ios_base::binary |
				ios_base::trunc | ios_base::out);
			if (!output_stream_.is_open())
				throw Error("The file could not be opened for writing");
		}

		output_ = format->create_output(file_name, device, options);
		auto meta = context_->create_meta_packet(
			{{::sigrok::ConfigKey::SAMPLERATE,
				Glib::Variant<guint64>::create(samplerate)}});
		output_->receive(meta);

#ifdef HAVE_SR_HEADER_PACKET_DATETIME
		auto header = context_->create_header_packet(start_time);
#else
		Glib::TimeVal start_time_val;
		start_time_val.tv_sec = start_time.to_unix();
		start_time_val.tv_usec = start_time.get_microsecond();
		auto header = context_->create_header_packet(start_time_val);
#endif
		output_->receive(header);
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokFileWriter::receive(shared_ptr<::sigrok::Packet> packet)
{
	const string data = output_->receive(packet);
	if (output_stream_.is_open())
		output_stream_ << data;
}

void SigrokFileWriter::send_logic(const uint8_t *data, size_t data_size,
	unsigned int unit_size)
{
	try {
		receive(context_->create_logic_packet((void*)data, data_size, unit_size));
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokFileWriter::send_analog(const shared_ptr<Channel> &channel,
	const float *data, size_t num_samples)
{
	shared_ptr<::sigrok::Channel> sr_channel;

	const shared_ptr<SigrokChannel> wrapped =
		dynamic_pointer_cast<SigrokChannel>(channel);
	if (wrapped) {
		sr_channel = wrapped->sr_channel();
	} else {
		const auto iter = channel_map.find(channel.get());
		if (iter == channel_map.end())
			throw Error("Channel does not belong to the saved device");
		sr_channel = iter->second;
	}

	try {
		receive(context_->create_analog_packet(
			vector<shared_ptr<::sigrok::Channel> >{sr_channel},
			(float*)data, num_samples,
			::sigrok::Quantity::VOLTAGE, ::sigrok::Unit::VOLT,
			vector<const ::sigrok::QuantityFlag *>()));
	} catch (::sigrok::Error &e) {
		throw Error(e.what());
	}
}

void SigrokFileWriter::end()
{
	try {
		receive(context_->create_end_packet());
	} catch (::sigrok::Error &e) {
		output_.reset();
		output_stream_.close();
		throw Error(e.what());
	}

	output_.reset();
	output_stream_.close();
}

} // namespace sigrok
} // namespace backend
} // namespace pv
