/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2012-14 Joel Holdsworth <joel@airwebreathe.org.uk>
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

#include <algorithm>
#include <cassert>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>

#include <sys/stat.h>

#include <QDebug>
#include <QDir>
#include <QFileInfo>

#include "devicemanager.hpp"
#include "mainwindow.hpp"
#include "session.hpp"
#include "util.hpp"

#include "data/analog.hpp"
#include "backend/config.hpp"
#include "data/analogmeasure.hpp"
#include "data/autoset.hpp"
#include "data/analogsegment.hpp"
#include "data/decode/decoder.hpp"
#include "data/logic.hpp"
#include "data/logicsegment.hpp"
#include "data/mathsignal.hpp"
#include "data/signalbase.hpp"

#include "backend/backend.hpp"
#include "backend/device.hpp"
#include "backend/error.hpp"

#include "toolbars/mainbar.hpp"

#include "views/trace/analogsignal.hpp"
#include "views/trace/decodetrace.hpp"
#include "views/trace/logicsignal.hpp"
#include "views/trace/signal.hpp"
#include "views/trace/view.hpp"


#ifdef ENABLE_FLOW
#include <gstreamermm.h>
#include <libsigrokflow/libsigrokflow.hpp>
#endif

#ifdef ENABLE_DECODE
#include <libsigrokdecode/libsigrokdecode.h>
#include "data/decodesignal.hpp"
#endif

using std::bad_alloc;
using std::dynamic_pointer_cast;
using std::find_if;
using std::function;
using std::list;
using std::lock_guard;
using std::make_pair;
using std::make_shared;
using std::map;
using std::max;
using std::move;
using std::mutex;
using std::pair;
using std::recursive_mutex;
using std::runtime_error;
using std::shared_ptr;
using std::string;
#ifdef ENABLE_FLOW
using std::unique_lock;
#endif
using std::unique_ptr;
using std::vector;


using Glib::VariantBase;

using pv::backend::Channel;
using pv::backend::ConfigId;
using pv::backend::Error;

#ifdef ENABLE_FLOW
using Gst::Bus;
using Gst::ElementFactory;
using Gst::Pipeline;
#endif

using pv::data::SignalGroup;
using pv::util::Timestamp;
using pv::views::trace::Signal;
using pv::views::trace::AnalogSignal;
using pv::views::trace::LogicSignal;

namespace pv {

static const uint64_t DefaultLoopCapacity = 10000000;

Session::Session(DeviceManager &device_manager, QString name) :
	shutting_down_(false),
	device_manager_(device_manager),
	default_name_(name),
	name_(name),
	capture_state_(Stopped),
	cur_samplerate_(0),
	data_saved_(true),
	collect_mode_(CollectSingle),
	repeat_interval_ms_(1000),
	ignore_trigger_(false),
	loop_capacity_(0),
	memory_limit_mb_(0),
	trim_after_stop_ms_(0),
	memory_limit_samples_(0),
	memory_limit_reached_(false),
	decoder_behind_(false),
	soft_trigger_kind_(0),
	soft_triggered_(false),
	soft_trigger_sample_(0),
	soft_before_samples_(0),
	soft_after_samples_(0),
	protocol_holdoff_samples_(0),
	soft_stop_sent_(false),
	stop_requested_(false),
	acq_start_known_(false)
{
	// Use this name also for the QObject instance
	setObjectName(name_);
}

Session::~Session()
{
	shutting_down_ = true;

	// Stop and join to the thread
	stop_capture();

	if (device_)
		device_->set_data_sink(nullptr);

	for (SignalGroup* group : signal_groups_) {
		group->clear();
		delete group;
	}
}

DeviceManager& Session::device_manager()
{
	return device_manager_;
}

const DeviceManager& Session::device_manager() const
{
	return device_manager_;
}

shared_ptr<backend::Device> Session::device() const
{
	return device_;
}

QString Session::name() const
{
	return name_;
}

void Session::set_name(QString name)
{
	if (default_name_.isEmpty())
		default_name_ = name;

	name_ = name;

	// Use this name also for the QObject instance
	setObjectName(name_);

	name_changed();
}

QString Session::save_path() const
{
	return save_path_;
}

void Session::set_save_path(QString path)
{
	save_path_ = path;
}

const vector< shared_ptr<views::ViewBase> > Session::views() const
{
	return views_;
}

shared_ptr<views::ViewBase> Session::main_view() const
{
	return main_view_;
}

void Session::set_main_bar(shared_ptr<pv::toolbars::MainBar> main_bar)
{
	main_bar_ = main_bar;
}

shared_ptr<pv::toolbars::MainBar> Session::main_bar() const
{
	return main_bar_;
}

MeasureSetup& Session::measure_setup()
{
	return measure_setup_;
}

SearchSetup& Session::search_setup()
{
	return search_setup_;
}

TriggerSetup& Session::trigger_setup()
{
	return trigger_setup_;
}

static string trigger_conditions(const QString &text, size_t num_channels)
{
	string conditions = text.simplified().remove(' ').toUpper().toStdString();
	std::reverse(conditions.begin(), conditions.end());

	if (conditions.empty())
		conditions.assign(num_channels, 'X');

	return conditions;
}

void Session::apply_trigger_setup()
{
	if (!device_ || !device_->is_valid())
		throw Error(tr("No device").toStdString());

	if (trigger_setup_.kind >= TriggerSetupPulse)
		return;

	const size_t num_channels = device_->channels().size();

	backend::TriggerSpec spec;
	spec.kind = (backend::TriggerKind)trigger_setup_.kind;

	if (spec.kind == backend::TriggerKind::Simple) {
		spec = device_->trigger();
		spec.kind = backend::TriggerKind::Simple;
		spec.staged.clear();
		device_->set_trigger(spec);
		return;
	}

	for (const TriggerStageSetup &stage : trigger_setup_.stages)
		spec.staged.push_back({
			trigger_conditions(stage.conditions0, num_channels),
			trigger_conditions(stage.conditions1, num_channels),
			stage.combine_with_and, stage.invert0, stage.invert1,
			(uint32_t)max(stage.count, 0), stage.contiguous});

	spec.serial.start_conditions =
		trigger_conditions(trigger_setup_.serial_start, num_channels);
	spec.serial.stop_conditions =
		trigger_conditions(trigger_setup_.serial_stop, num_channels);
	spec.serial.clock_conditions =
		trigger_conditions(trigger_setup_.serial_clock, num_channels);
	spec.serial.data_channel = max(trigger_setup_.serial_data_channel, 0);
	spec.serial.data_bits = max(trigger_setup_.serial_data_bits, 0);
	spec.serial.data_value =
		trigger_conditions(trigger_setup_.serial_data_value, num_channels);

	device_->set_trigger(spec);
}

bool Session::stop_was_requested() const
{
	return stop_requested_;
}

QString Session::automation_owner() const
{
	return automation_owner_;
}

void Session::set_automation_owner(const QString &owner)
{
	if (owner == automation_owner_)
		return;

	automation_owner_ = owner;
	automation_owner_changed();
}

bool Session::data_saved() const
{
	return data_saved_;
}

void Session::save_setup(QSettings &settings) const
{
	int i;
	int decode_signal_count = 0;
	int gen_signal_count = 0;

	// Save channels and decoders
	for (const shared_ptr<data::SignalBase>& base : signalbases_) {
#ifdef ENABLE_DECODE
		if (base->is_decode_signal()) {
			settings.beginGroup("decode_signal" + QString::number(decode_signal_count++));
			base->save_settings(settings);
			settings.endGroup();
		} else
#endif
		if (base->is_generated()) {
			settings.beginGroup("generated_signal" + QString::number(gen_signal_count++));
			settings.setValue("type", base->type());
			base->save_settings(settings);
			settings.endGroup();
		} else {
			settings.beginGroup(base->internal_name());
			base->save_settings(settings);
			settings.endGroup();
		}
	}

	settings.setValue("decode_signals", decode_signal_count);
	settings.setValue("generated_signals", gen_signal_count);

	settings.setValue("collect_mode", (int)collect_mode_);
	settings.setValue("repeat_interval", repeat_interval_ms_);
	settings.setValue("memory_limit", memory_limit_mb_);
	settings.setValue("capture_notes", capture_notes_);
	// 0 when it is not known, rather than the time a file was loaded.
	settings.setValue("acquisition_start", acq_start_known_ ?
		acquisition_start_microseconds() : 0);
	settings.setValue("trim_after_stop", trim_after_stop_ms_);

	settings.beginGroup("analysis_measure");
	measure_setup_.save(settings);
	settings.endGroup();

	settings.beginGroup("analysis_search");
	search_setup_.save(settings);
	settings.endGroup();

	settings.beginGroup("analysis_trigger");
	trigger_setup_.save(settings);
	settings.endGroup();

	// Save view states and their signal settings
	// Note: main_view must be saved as view0
	i = 0;
	settings.beginGroup("view" + QString::number(i++));
	main_view_->save_settings(settings);
	settings.endGroup();

	for (const shared_ptr<views::ViewBase>& view : views_) {
		if (view != main_view_) {
			settings.beginGroup("view" + QString::number(i++));
			settings.setValue("type", view->get_type());
			view->save_settings(settings);
			settings.endGroup();
		}
	}

	settings.setValue("views", i);

	int view_id = 0;
	i = 0;
	for (const shared_ptr<views::ViewBase>& vb : views_) {
		shared_ptr<views::trace::View> tv = dynamic_pointer_cast<views::trace::View>(vb);
		if (tv) {
			for (const shared_ptr<views::trace::TimeItem>& time_item : tv->time_items()) {

				const shared_ptr<views::trace::Flag> flag =
					dynamic_pointer_cast<views::trace::Flag>(time_item);
				if (flag) {
					if (!flag->enabled())
						continue;

					settings.beginGroup("meta_obj" + QString::number(i++));
					settings.setValue("type", "time_marker");
					settings.setValue("assoc_view", view_id);
					GlobalSettings::store_timestamp(settings, "time", flag->time());
					settings.setValue("text", flag->get_text());
					settings.setValue("color", flag->color().name());
					settings.setValue("note", flag->note());
					settings.endGroup();
				}
			}

			if (tv->cursors_shown()) {
				settings.beginGroup("meta_obj" + QString::number(i++));
				settings.setValue("type", "selection");
				settings.setValue("assoc_view", view_id);
				const shared_ptr<views::trace::CursorPair> cp = tv->cursors();
				GlobalSettings::store_timestamp(settings, "start_time", cp->first()->time());
				GlobalSettings::store_timestamp(settings, "end_time", cp->second()->time());
				settings.endGroup();
			}
		}

		view_id++;
	}

	settings.setValue("meta_objs", i);
}

void Session::save_settings(QSettings &settings) const
{
	map<string, string> dev_info;
	list<string> key_list;

	if (device_) {
		if (device_->kind() == backend::DeviceKind::Hardware) {
			settings.setValue("device_type", "hardware");
			settings.beginGroup("device");

			key_list.emplace_back("vendor");
			key_list.emplace_back("model");
			key_list.emplace_back("version");
			key_list.emplace_back("serial_num");
			key_list.emplace_back("connection_id");

			dev_info = device_manager_.get_device_info(device_);

			for (string& key : key_list) {
				if (dev_info.count(key))
					settings.setValue(QString::fromUtf8(key.c_str()),
							QString::fromUtf8(dev_info.at(key).c_str()));
				else
					settings.remove(QString::fromUtf8(key.c_str()));
			}

			settings.endGroup();
		}

		// Having saved the data to srzip overrides the current device. This is
		// a crappy hack around the fact that saving e.g. an imported file to
		// srzip would require changing the underlying libsigrok device
		if (!save_path_.isEmpty()) {
			QFileInfo fi = QFileInfo(QDir(save_path_), name_);
			settings.setValue("device_type", "sessionfile");
			settings.beginGroup("device");
			settings.setValue("filename", fi.absoluteFilePath());
			settings.endGroup();
		} else {
			if (device_->kind() == backend::DeviceKind::SessionFile) {
				settings.setValue("device_type", "sessionfile");
				settings.beginGroup("device");
				settings.setValue("filename", QString::fromStdString(
					device_->full_name()));
				settings.endGroup();
			}

			if (device_->kind() == backend::DeviceKind::InputFile) {
				settings.setValue("device_type", "inputfile");
				settings.beginGroup("device");
				device_->save_meta_to_settings(settings);
				settings.endGroup();
			}
		}

		save_setup(settings);
	}
}

void Session::restore_setup(QSettings &settings)
{
	// Restore channels
	for (shared_ptr<data::SignalBase> base : signalbases_) {
		settings.beginGroup(base->internal_name());
		base->restore_settings(settings);
		settings.endGroup();
	}

	if (settings.contains("collect_mode"))
		collect_mode_ = (CollectMode)settings.value("collect_mode").toInt();
	if (settings.contains("repeat_interval"))
		set_repeat_interval(settings.value("repeat_interval").toInt());
	set_memory_limit(settings.value("memory_limit", 0).toInt());
	capture_notes_ = settings.value("capture_notes").toString();
	const qint64 start = settings.value("acquisition_start", 0).toLongLong();
	if (start > 0) {
		acq_start_time_ = Glib::DateTime::create_now_utc(start / 1000000)
			.add_seconds((start % 1000000) / 1e6);
		acq_start_known_ = true;
	}
	set_trim_after_stop(settings.value("trim_after_stop", 0).toInt());

	settings.beginGroup("analysis_measure");
	measure_setup_.restore(settings);
	settings.endGroup();

	settings.beginGroup("analysis_search");
	search_setup_.restore(settings);
	settings.endGroup();

	settings.beginGroup("analysis_trigger");
	trigger_setup_.restore(settings);
	settings.endGroup();

	if (trigger_setup_.kind != 0) {
		try {
			apply_trigger_setup();
		} catch (Error& e) {
			qWarning() << "The saved trigger could not be applied:" << e.what();
		}
	}

	analysis_setup_restored();

	// Restore generated signals
	int gen_signal_count = settings.value("generated_signals").toInt();

	for (int i = 0; i < gen_signal_count; i++) {
		settings.beginGroup("generated_signal" + QString::number(i));
		SignalBase::ChannelType type = (SignalBase::ChannelType)settings.value("type").toInt();
		shared_ptr<data::SignalBase> signal;

		if (type == SignalBase::MathChannel)
			signal = make_shared<data::MathSignal>(*this);
		else
			qWarning() << tr("Can't restore generated signal of unknown type %1 (%2)") \
				.arg((int)type) \
				.arg(settings.value("name").toString());

		if (signal) {
			add_generated_signal(signal);
			signal->restore_settings(settings);
		}

		settings.endGroup();
	}

	// Restore decoders
#ifdef ENABLE_DECODE
	int decode_signal_count = settings.value("decode_signals").toInt();

	for (int i = 0; i < decode_signal_count; i++) {
		settings.beginGroup("decode_signal" + QString::number(i));
		shared_ptr<data::DecodeSignal> signal = add_decode_signal();
		signal->restore_settings(settings);
		settings.endGroup();
	}
#endif

	// Restore views
	int views = settings.value("views").toInt();

	for (int i = 0; i < views; i++) {
		settings.beginGroup("view" + QString::number(i));

		if (i > 0) {
			views::ViewType type = (views::ViewType)settings.value("type").toInt();
			add_view(type, this);
			views_.back()->restore_settings(settings);
		} else
			main_view_->restore_settings(settings);

		settings.endGroup();
	}

	// Restore meta objects like markers and cursors
	int meta_objs = settings.value("meta_objs").toInt();

	for (int i = 0; i < meta_objs; i++) {
		settings.beginGroup("meta_obj" + QString::number(i));

		shared_ptr<views::ViewBase> vb;
		shared_ptr<views::trace::View> tv;
		if (settings.contains("assoc_view"))
			vb = views_.at(settings.value("assoc_view").toInt());

		if (vb)
			tv = dynamic_pointer_cast<views::trace::View>(vb);

		const QString type = settings.value("type").toString();

		if ((type == "time_marker") && tv) {
			Timestamp ts = GlobalSettings::restore_timestamp(settings, "time");
			shared_ptr<views::trace::Flag> flag = tv->add_flag(ts);
			flag->set_text(settings.value("text").toString());
			if (settings.contains("color"))
				flag->set_color(QColor(settings.value("color").toString()));
			flag->set_note(settings.value("note").toString());
		}

		if ((type == "selection") && tv) {
			Timestamp start = GlobalSettings::restore_timestamp(settings, "start_time");
			Timestamp end = GlobalSettings::restore_timestamp(settings, "end_time");
			tv->set_cursors(start, end);
			tv->show_cursors();
		}

		settings.endGroup();
	}
}

void Session::restore_settings(QSettings &settings)
{
	shared_ptr<backend::Device> device;

	const QString device_type = settings.value("device_type").toString();

	if (device_type == "hardware") {
		map<string, string> dev_info;
		list<string> key_list;

		// Re-select last used device if possible but only if it's not demo
		settings.beginGroup("device");
		key_list.emplace_back("vendor");
		key_list.emplace_back("model");
		key_list.emplace_back("version");
		key_list.emplace_back("serial_num");
		key_list.emplace_back("connection_id");

		for (string key : key_list) {
			const QString k = QString::fromStdString(key);
			if (!settings.contains(k))
				continue;

			const string value = settings.value(k).toString().toStdString();
			if (!value.empty())
				dev_info.insert(make_pair(key, value));
		}

		if (dev_info.count("model") > 0)
			device = device_manager_.find_device_from_info(dev_info);

		if (device)
			set_device(device);

		settings.endGroup();

		if (device)
			restore_setup(settings);
	}

	QString filename;
	if ((device_type == "sessionfile") || (device_type == "inputfile")) {
		if (device_type == "sessionfile") {
			settings.beginGroup("device");
			filename = settings.value("filename").toString();
			settings.endGroup();

			if (QFileInfo(filename).isReadable())
				device = device_manager_.create_session_file(
					filename.toStdString());
		}

		if (device_type == "inputfile") {
			settings.beginGroup("device");
			device = device_manager_.file_backend().restore_input_file(settings);
			settings.endGroup();
		}


		if (device) {
			set_device(device);
			restore_setup(settings);

			start_capture([](QString infoMessage) {
				// TODO Emulate noquote()
				qDebug() << "Session error:" << infoMessage; });

			set_name(QString::fromStdString(
				device->display_name(device_manager_)));

			if (!filename.isEmpty()) {
				// Only set the save path if we load an srzip file
				if (device_type == "sessionfile")
					set_save_path(QFileInfo(filename).absolutePath());

				set_name(QFileInfo(filename).fileName());
			}
		}
	}
}

void Session::select_device(shared_ptr<backend::Device> device)
{
	try {
		if (device)
			set_device(device);
		else
			set_default_device();
	} catch (const QString &e) {
		MainWindow::show_session_error(tr("Failed to select device"), e);
	}
}

void Session::set_device(shared_ptr<backend::Device> device)
{
	assert(device);

	// Ensure we are not capturing before setting the device
	stop_capture();

	if (device_) {
		device_->set_data_sink(nullptr);
		device_->close();
	}

	device_.reset();

	// Revert name back to default name (e.g. "Session 1") as the data is gone
	name_ = default_name_;
	name_changed();

	// Remove all stored data and reset all views
	for (shared_ptr<views::ViewBase> view : views_) {
		view->clear_signalbases();
#ifdef ENABLE_DECODE
		view->clear_decode_signals();
#endif
		view->reset_view_state();
	}

	for (SignalGroup* group : signal_groups_) {
		group->clear();
		delete group;
	}
	signal_groups_.clear();

	for (const shared_ptr<data::SignalData>& d : all_signal_data_)
		d->clear();

	all_signal_data_.clear();
	signalbases_.clear();
	cur_logic_segment_.reset();

	for (auto& entry : cur_analog_segments_) {
		shared_ptr<backend::Channel>(entry.first).reset();
		shared_ptr<data::AnalogSegment>(entry.second).reset();
	}

	logic_data_.reset();

	signals_changed();

	device_ = std::move(device);
	acq_start_known_ = false;

	try {
		device_->open();
	} catch (const QString &e) {
		device_.reset();
		MainWindow::show_session_error(tr("Failed to open device"), e);
	} catch (const Error &e) {
		device_.reset();
		MainWindow::show_session_error(tr("Failed to open device"), QString(e.what()));
	}

	if (device_) {
		device_->set_data_sink(this);

		update_signals();
	}

	device_changed();
}

void Session::set_device_mode(int mode)
{
	if (!device_ || (device_->mode() == mode))
		return;

	stop_capture();

	try {
		device_->set_mode(mode);
	} catch (const Error &e) {
		MainWindow::show_session_error(tr("Failed to change the device mode"),
			QString(e.what()));
		return;
	}

	for (shared_ptr<views::ViewBase> view : views_) {
		view->clear_signalbases();
#ifdef ENABLE_DECODE
		view->clear_decode_signals();
#endif
		view->reset_view_state();
	}

	for (SignalGroup* group : signal_groups_) {
		group->clear();
		delete group;
	}
	signal_groups_.clear();

	for (const shared_ptr<data::SignalData>& d : all_signal_data_)
		d->clear();

	all_signal_data_.clear();
	signalbases_.clear();
	cur_logic_segment_.reset();
	cur_analog_segments_.clear();
	logic_data_.reset();

	signals_changed();

	update_signals();

	device_changed();
}

void Session::set_default_device()
{
	const list< shared_ptr<backend::Device> > &devices =
		device_manager_.devices();

	if (devices.empty())
		return;

	// Try and find the demo device and select that by default
	const auto iter = find_if(devices.begin(), devices.end(),
		[] (const shared_ptr<backend::Device> &d) {
			return d->driver_name() == "demo"; });
	set_device((iter == devices.end()) ? devices.front() : *iter);
}

bool Session::using_file_device() const
{
	return device_ && (device_->kind() != backend::DeviceKind::Hardware);
}

void Session::load_init_file(const string &file_name,
	const string &format, const string &setup_file_name)
{
	shared_ptr<backend::FileFormat> input_format;
	map<string, Glib::VariantBase> input_opts;

	if (!format.empty()) {
		const vector< shared_ptr<backend::FileFormat> > formats =
			device_manager_.file_backend().input_formats();
		auto user_opts = pv::util::split_string(format, ":");
		string user_name = user_opts.front();
		user_opts.erase(user_opts.begin());
		const auto iter = find_if(formats.begin(), formats.end(),
			[&](const shared_ptr<backend::FileFormat> &f) {
				return f->name() == user_name; });
		if (iter == formats.end()) {
			MainWindow::show_session_error(tr("Error"),
				tr("Unexpected input format: %1").arg(QString::fromStdString(format)));
			return;
		}
		input_format = *iter;
		input_opts = input_format->parse_options(user_opts);
	}

	load_file(QString::fromStdString(file_name), QString::fromStdString(setup_file_name),
		input_format, input_opts);
}

void Session::load_file(QString file_name, QString setup_file_name,
	shared_ptr<backend::FileFormat> format, const map<string, Glib::VariantBase> &options)
{
	const QString errorMessage(
		QString("Failed to load file %1").arg(file_name));

	// In the absence of a caller's format spec, try to auto detect.
	// Assume "sigrok session file" upon lookup miss.
	try {
		if (!format && (&device_manager_.backend_for_file(
			file_name.toStdString()) == &device_manager_.file_backend()))
			format = device_manager_.file_backend().input_format_match(
				file_name.toStdString());

		if (format)
			set_device(device_manager_.file_backend().create_input_file(
				file_name.toStdString(), format, options));
		else
			set_device(device_manager_.create_session_file(
				file_name.toStdString()));
	} catch (Error& e) {
		MainWindow::show_session_error(tr("Failed to load %1").arg(file_name), e.what());
		return;
	}

	if (!device_) {
		MainWindow::show_session_error(errorMessage, "");
		return;
	}

	// Use the input file with .pvs extension if no setup file was given
	if (setup_file_name.isEmpty()) {
		setup_file_name = file_name;
		setup_file_name.truncate(setup_file_name.lastIndexOf('.'));
		setup_file_name.append(".pvs");
	}

	if (QFileInfo::exists(setup_file_name) && QFileInfo(setup_file_name).isReadable()) {
		QSettings settings_storage(setup_file_name, QSettings::IniFormat);
		restore_setup(settings_storage);
	}

	main_bar_->update_device_list();

	start_capture([&, errorMessage](QString infoMessage) {
		Q_EMIT session_error_raised(errorMessage, infoMessage); });

	// Only set save path if we loaded an srzip file
	if (device_->kind() == backend::DeviceKind::SessionFile)
		set_save_path(QFileInfo(file_name).absolutePath());

	set_name(QFileInfo(file_name).fileName());
}

Session::capture_state Session::get_capture_state() const
{
	lock_guard<mutex> lock(sampling_mutex_);
	return capture_state_;
}

Session::CollectMode Session::collect_mode() const
{
	return collect_mode_;
}

void Session::set_collect_mode(CollectMode mode)
{
	collect_mode_ = mode;
}

void Session::set_until_stopped(bool enable)
{
	until_stopped_ = enable;
}

int Session::repeat_interval() const
{
	return repeat_interval_ms_;
}

void Session::set_repeat_interval(int milliseconds)
{
	repeat_interval_ms_ = max(milliseconds, 100);
}

int Session::memory_limit() const
{
	return memory_limit_mb_;
}

void Session::set_memory_limit(int megabytes)
{
	memory_limit_mb_ = max(megabytes, 0);
}

int Session::trim_after_stop() const
{
	return trim_after_stop_ms_;
}

void Session::set_trim_after_stop(int milliseconds)
{
	trim_after_stop_ms_ = max(milliseconds, 0);
}

void Session::start_capture(function<void (const QString)> error_handler,
	bool ignore_trigger)
{
	if (!device_) {
		error_handler(tr("No active device set, can't start acquisition."));
		return;
	}

	stop_capture();

	if (GlobalSettings().value(
		GlobalSettings::Key_View_ScopeTriggerCentred, false).toBool()) {
		const shared_ptr<backend::ConfigItem> position =
			find_option("horiz_triggerpos");
		try {
			if (position && position->can_set())
				position->set(backend::numeric_variant_like(position->get(), 50));
		} catch (Error &e) {
			qWarning() << "Centring the trigger position failed:" << e.what();
		}
	}

	// Check that at least one channel is enabled
	if (device_->is_valid()) {
		const auto channels = device_->channels();
		if (!any_of(channels.begin(), channels.end(),
			[](shared_ptr<Channel> channel) {
				return channel->enabled(); })) {
			error_handler(tr("No channels enabled."));
			return;
		}
	}

	// Clear signal data
	for (const shared_ptr<data::SignalData>& d : all_signal_data_)
		d->clear();

	trigger_list_.clear();
	segment_sample_count_.clear();

	// Revert name back to default name (e.g. "Session 1") for real devices
	// as the (possibly saved) data is gone. File devices keep their name.
	if (device_->kind() == backend::DeviceKind::Hardware) {
		name_ = default_name_;
		name_changed();
	}

	// A file holds no start time of its own: one restored from its setup
	// file is kept. Without one, the load time stands in for it, but is
	// not known to be the recording start.
	if (device_->kind() == backend::DeviceKind::Hardware) {
		acq_start_time_ = Glib::DateTime::create_now_local();
		acq_start_known_ = true;
	} else if (!acq_start_known_)
		acq_start_time_ = Glib::DateTime::create_now_local();

	stop_requested_ = false;
	ignore_trigger_ = ignore_trigger;

	// Begin the session
	sampling_thread_ = std::thread(&Session::sample_thread_proc, this, error_handler);
}

void Session::stop_capture()
{
	{
		lock_guard<mutex> lock(repeat_mutex_);
		stop_requested_ = true;
	}
	repeat_cond_.notify_all();

	if (get_capture_state() != Stopped)
		device_->stop();

	// Check that sampling stopped
	if (sampling_thread_.joinable())
		sampling_thread_.join();
}

void Session::register_view(shared_ptr<views::ViewBase> view)
{
	if (views_.empty())
		main_view_ = view;

	views_.push_back(view);

	// Add all device signals
	update_signals();

	// Add all other signals
	vector< shared_ptr<data::SignalBase> > view_signalbases = view->signalbases();

	for (const shared_ptr<data::SignalBase>& signalbase : signalbases_) {
		const int sb_exists = count_if(
			view_signalbases.cbegin(), view_signalbases.cend(),
			[&](const shared_ptr<data::SignalBase> &sb) {
				return sb == signalbase;
			});

		// Add the signal to the view if it doesn't have it yet
		if (!sb_exists)
			switch (signalbase->type()) {
			case data::SignalBase::AnalogChannel:
			case data::SignalBase::LogicChannel:
			case data::SignalBase::MathChannel:
				view->add_signalbase(signalbase);
				break;
			case data::SignalBase::DecodeChannel:
#ifdef ENABLE_DECODE
				view->add_decode_signal(dynamic_pointer_cast<data::DecodeSignal>(signalbase));
#endif
				break;
			}
	}

	signals_changed();
}

void Session::deregister_view(shared_ptr<views::ViewBase> view)
{
	views_.erase(std::remove_if(views_.begin(), views_.end(),
		[&](shared_ptr<views::ViewBase> v) { return v == view; }),
		views_.end());

	if (views_.empty()) {
		main_view_.reset();

		// Without a view there can be no main bar
		main_bar_.reset();
	}
}

bool Session::has_view(shared_ptr<views::ViewBase> view)
{
	for (shared_ptr<views::ViewBase>& v : views_)
		if (v == view)
			return true;

	return false;
}

double Session::get_samplerate() const
{
	double samplerate = 0.0;

	for (const shared_ptr<pv::data::SignalData>& d : all_signal_data_) {
		assert(d);
		const vector< shared_ptr<pv::data::Segment> > segments =
			d->segments();
		for (const shared_ptr<pv::data::Segment>& s : segments)
			samplerate = max(samplerate, s->samplerate());
	}
	// If there is no sample rate given we use samples as unit
	if (samplerate == 0.0)
		samplerate = 1.0;

	return samplerate;
}

Glib::DateTime Session::get_acquisition_start_time() const
{
	return acq_start_time_;
}

bool Session::acquisition_start_known() const
{
	return acq_start_known_;
}

qint64 Session::acquisition_start_microseconds() const
{
	if (!acq_start_time_)
		return 0;

	return (qint64)acq_start_time_.to_unix() * 1000000 +
		acq_start_time_.get_microsecond();
}

QString Session::capture_notes() const
{
	return capture_notes_;
}

void Session::set_capture_notes(const QString &notes)
{
	capture_notes_ = notes;
}

uint32_t Session::get_highest_segment_id() const
{
	return highest_segment_id_;
}

uint64_t Session::get_segment_sample_count(uint32_t segment_id) const
{
	if (segment_id < segment_sample_count_.size())
		return segment_sample_count_[segment_id];
	else
		return 0;
}

vector<util::Timestamp> Session::get_triggers(uint32_t segment_id) const
{
	vector<util::Timestamp> result;

	for (const pair<uint32_t, util::Timestamp>& entry : trigger_list_)
		if (entry.first == segment_id)
			result.push_back(entry.second);

	return result;
}

Session::SoftwareTrigger Session::software_trigger() const
{
	SoftwareTrigger trigger;
	trigger.fired = soft_triggered_;
	trigger.sample = soft_trigger_sample_;
	trigger.before = soft_before_samples_;
	trigger.after = soft_after_samples_;
	return trigger;
}

const vector< shared_ptr<data::SignalBase> > Session::signalbases() const
{
	return signalbases_;
}

uint32_t Session::get_signal_count(data::SignalBase::ChannelType type) const
{
	return count_if(signalbases_.begin(), signalbases_.end(),
		[&] (shared_ptr<SignalBase> sb) { return sb->type() == type; });
}

uint32_t Session::get_next_signal_index(data::SignalBase::ChannelType type)
{
	next_index_list_[type]++;
	return next_index_list_[type];
}

void Session::add_generated_signal(shared_ptr<data::SignalBase> signal)
{
	signalbases_.push_back(signal);

	for (shared_ptr<views::ViewBase>& view : views_)
		view->add_signalbase(signal);

	update_signals();
}

void Session::remove_generated_signal(shared_ptr<data::SignalBase> signal)
{
	if (shutting_down_)
		return;

	signalbases_.erase(std::remove_if(signalbases_.begin(), signalbases_.end(),
		[&](shared_ptr<data::SignalBase> s) { return s == signal; }),
		signalbases_.end());

	for (shared_ptr<views::ViewBase>& view : views_)
		view->remove_signalbase(signal);

	update_signals();
}

#ifdef ENABLE_DECODE
shared_ptr<data::DecodeSignal> Session::add_decode_signal()
{
	shared_ptr<data::DecodeSignal> signal;

	try {
		// Create the decode signal
		signal = make_shared<data::DecodeSignal>(*this);

		connect(signal.get(), SIGNAL(fell_behind()),
			this, SLOT(on_decoder_fell_behind()), Qt::QueuedConnection);
		connect(signal.get(), SIGNAL(new_annotations()),
			this, SLOT(on_protocol_annotations()), Qt::QueuedConnection);

		signalbases_.push_back(signal);

		// Add the decode signal to all views
		for (shared_ptr<views::ViewBase>& view : views_)
			view->add_decode_signal(signal);
	} catch (runtime_error& e) {
		remove_decode_signal(signal);
		return nullptr;
	}

	signals_changed();

	return signal;
}

void Session::remove_decode_signal(shared_ptr<data::DecodeSignal> signal)
{
	if (shutting_down_)
		return;

	signalbases_.erase(std::remove_if(signalbases_.begin(), signalbases_.end(),
		[&](shared_ptr<data::SignalBase> s) { return s == signal; }),
		signalbases_.end());

	for (shared_ptr<views::ViewBase>& view : views_)
		view->remove_decode_signal(signal);

	signals_changed();
}
#endif

bool Session::all_segments_complete(uint32_t segment_id) const
{
	bool all_complete = true;

	for (const shared_ptr<data::SignalBase>& base : signalbases_)
		if (!base->segment_is_complete(segment_id))
			all_complete = false;

	return all_complete;
}

MetadataObjManager* Session::metadata_obj_manager()
{
	return &metadata_obj_manager_;
}

void Session::set_capture_state(capture_state state)
{
	if (state == capture_state_)
		return;

	if (state == Running)
		acq_time_.restart();
	if (state == Stopped)
		qDebug("Acquisition took %.2f s", acq_time_.elapsed() / 1000.);

	{
		lock_guard<mutex> lock(sampling_mutex_);
		capture_state_ = state;
	}

	capture_state_changed(state);
}

void Session::update_signals()
{
	if (!device_) {
		signalbases_.clear();
		logic_data_.reset();
		for (shared_ptr<views::ViewBase>& view : views_) {
			view->clear_signalbases();
#ifdef ENABLE_DECODE
			view->clear_decode_signals();
#endif
		}
		return;
	}

	lock_guard<recursive_mutex> lock(data_mutex_);

	if (!device_->is_valid()) {
		signalbases_.clear();
		logic_data_.reset();
		for (shared_ptr<views::ViewBase>& view : views_) {
			view->clear_signalbases();
#ifdef ENABLE_DECODE
			view->clear_decode_signals();
#endif
		}
		return;
	}

	// Detect what data types we will receive
	auto channels = device_->channels();
	unsigned int logic_channel_count = count_if(
		channels.begin(), channels.end(),
		[] (shared_ptr<Channel> channel) {
			return channel->type() == backend::ChannelType::Logic; });

	// Create a common data container for the logic signalbases
	{
		lock_guard<recursive_mutex> data_lock(data_mutex_);

		if (logic_channel_count == 0) {
			logic_data_.reset();
		} else if (!logic_data_ ||
			logic_data_->num_channels() != logic_channel_count) {
			logic_data_.reset(new data::Logic(logic_channel_count));
			assert(logic_data_);
		}
	}

	// Create signalbases if necessary
	for (auto channel : channels) {

		// Try to find the channel in the list of existing signalbases
		const auto iter = find_if(signalbases_.cbegin(), signalbases_.cend(),
			[&](const shared_ptr<SignalBase> &sb) { return sb->channel() == channel; });

		// Not found, let's make a signalbase for it
		if (iter == signalbases_.cend()) {
			shared_ptr<SignalBase> signalbase;
			switch (channel->type()) {
			case backend::ChannelType::Logic:
				signalbase = make_shared<data::SignalBase>(channel, data::SignalBase::LogicChannel);
				signalbases_.push_back(signalbase);

				all_signal_data_.insert(logic_data_);
				signalbase->set_data(logic_data_);

				connect(this, SIGNAL(capture_state_changed(int)),
					signalbase.get(), SLOT(on_capture_state_changed(int)));
				break;

			case backend::ChannelType::Analog:
				signalbase = make_shared<data::SignalBase>(channel, data::SignalBase::AnalogChannel);
				signalbases_.push_back(signalbase);

				shared_ptr<data::Analog> data(new data::Analog());
				all_signal_data_.insert(data);
				signalbase->set_data(data);

				connect(this, SIGNAL(capture_state_changed(int)),
					signalbase.get(), SLOT(on_capture_state_changed(int)));
				break;
			}
		}
	}

	// Create and assign default signal groups if needed
	if (signal_groups_.empty()) {
		for (const shared_ptr<backend::ChannelGroup>& group : device_->channel_groups()) {
			if (group->channels().size() <= 1)
				continue;

			SignalGroup* sg = new SignalGroup(QString::fromStdString(group->name()));
			for (const shared_ptr<backend::Channel>& channel : group->channels()) {
				for (shared_ptr<data::SignalBase> s : signalbases_) {
					if (s->channel() == channel) {
						sg->append_signal(s);
						break;
					}
				}
			}
			signal_groups_.emplace_back(sg);
		}
	}

	// Update all views
	for (shared_ptr<views::ViewBase>& viewbase : views_) {
		vector< shared_ptr<SignalBase> > view_signalbases =
				viewbase->signalbases();

		// Add all non-decode signalbases that don't yet exist in the view
		for (shared_ptr<SignalBase>& session_sb : signalbases_) {
			if (session_sb->type() == SignalBase::DecodeChannel)
				continue;

			const auto iter = find_if(view_signalbases.cbegin(), view_signalbases.cend(),
				[&](const shared_ptr<SignalBase> &sb) { return sb == session_sb; });

			if (iter == view_signalbases.cend())
				viewbase->add_signalbase(session_sb);
		}

		// Remove all non-decode signalbases that no longer exist
		for (shared_ptr<SignalBase>& view_sb : view_signalbases) {
			if (view_sb->type() == SignalBase::DecodeChannel)
				continue;

			const auto iter = find_if(signalbases_.cbegin(), signalbases_.cend(),
				[&](const shared_ptr<SignalBase> &sb) {	return sb == view_sb; });

			if (iter == signalbases_.cend())
				viewbase->remove_signalbase(view_sb);
		}
	}

	signals_changed();
}

shared_ptr<data::SignalBase> Session::signalbase_from_channel(
	shared_ptr<backend::Channel> channel) const
{
	for (shared_ptr<data::SignalBase> sig : signalbases_) {
		assert(sig);
		if (sig->channel() == channel)
			return sig;
	}
	return shared_ptr<data::SignalBase>();
}

void Session::sample_thread_proc(function<void (const QString)> error_handler)
{
	assert(error_handler);

#ifdef ENABLE_FLOW
	pipeline_ = Pipeline::create();

	source_ = ElementFactory::create_element("filesrc", "source");
	sink_ = RefPtr<AppSink>::cast_dynamic(ElementFactory::create_element("appsink", "sink"));

	pipeline_->add(source_)->add(sink_);
	source_->link(sink_);

	source_->set_property("location", Glib::ustring("/tmp/dummy_binary"));

	sink_->set_property("emit-signals", TRUE);
	sink_->signal_new_sample().connect(sigc::mem_fun(*this, &Session::on_gst_new_sample));

	// Get the bus from the pipeline and add a bus watch to the default main context
	RefPtr<Bus> bus = pipeline_->get_bus();
	bus->add_watch(sigc::mem_fun(this, &Session::on_gst_bus_message));

	// Start pipeline and Wait until it finished processing
	pipeline_done_interrupt_ = false;
	pipeline_->set_state(Gst::STATE_PLAYING);

	unique_lock<mutex> pipeline_done_lock_(pipeline_done_mutex_);
	pipeline_done_cond_.wait(pipeline_done_lock_);

	// Let the pipeline free all resources
	pipeline_->set_state(Gst::STATE_NULL);

#else
	if (!device_)
		return;

	try {
		cur_samplerate_ = device_->read_config(ConfigId::Samplerate);
	} catch (Error& e) {
		cur_samplerate_ = 0;
	}

	out_of_memory_ = false;

	{
		lock_guard<recursive_mutex> lock(data_mutex_);
		cur_logic_segment_.reset();
		cur_analog_segments_.clear();
		for (shared_ptr<data::SignalBase> sb : signalbases_)
			sb->clear_sample_data();
	}
	highest_segment_id_ = -1;
	frame_began_ = false;

	const bool file_device = (device_->kind() != backend::DeviceKind::Hardware);
	const CollectMode mode = file_device ? CollectSingle : collect_mode_;

	const bool software_trigger = !file_device && !ignore_trigger_ &&
		(trigger_setup_.kind >= TriggerSetupPulse);
	const bool until_stopped = !file_device && until_stopped_ &&
		(mode == CollectSingle) && !software_trigger;
	const bool continuous = (mode == CollectLoop) || software_trigger ||
		until_stopped;

	unsigned int logic_bits = 0, analog_channels = 0;
	for (const shared_ptr<Channel> &channel : device_->channels()) {
		if (!channel->enabled())
			continue;
		if (channel->type() == backend::ChannelType::Logic)
			logic_bits = max(logic_bits, channel->index() + 1);
		else if (channel->type() == backend::ChannelType::Analog)
			analog_channels++;
	}
	const uint64_t bytes_per_sample = max((uint64_t)1,
		(uint64_t)((logic_bits + 7) / 8) + (uint64_t)analog_channels * sizeof(float));
	const uint64_t memory_samples = (memory_limit_mb_ > 0) ?
		max((uint64_t)1, (uint64_t)memory_limit_mb_ * 1000000 / bytes_per_sample) : 0;

	loop_capacity_ = 0;
	memory_limit_samples_ = 0;
	memory_limit_reached_ = false;
	decoder_behind_ = false;
	soft_trigger_kind_ = 0;
	soft_triggered_ = false;
	soft_stop_sent_ = false;
	pulse_evaluator_.reset();
	glitch_filter_.reset();
	glitch_widths_.clear();

	if (!file_device)
		for (const shared_ptr<data::SignalBase> &base : signalbases_)
			if ((base->type() == data::SignalBase::LogicChannel) &&
				(base->glitch_filter_width() > 0))
				glitch_widths_[base->logic_bit_index()] = (uint64_t)std::llround(
					base->glitch_filter_width() * cur_samplerate_);

	if (until_stopped) {
		// No ring buffer: everything from the start is kept, up to the
		// memory limit.
		if (!device_->set_continuous(true)) {
			error_handler(tr("The device cannot capture without a sample "
				"limit."));
			return;
		}
		memory_limit_samples_ = memory_samples;
	} else if (continuous) {
		uint64_t capacity = memory_samples;
		if (capacity == 0)
			capacity = device_->config_can_get(ConfigId::LimitSamples) ?
				device_->read_config(ConfigId::LimitSamples) : 0;
		if (capacity == 0)
			capacity = DefaultLoopCapacity;

		if (software_trigger) {
			soft_before_samples_ = (uint64_t)max(trigger_setup_.software_before_ms, 0) *
				cur_samplerate_ / 1000;
			soft_after_samples_ = (uint64_t)max(trigger_setup_.software_after_ms, 0) *
				cur_samplerate_ / 1000;
			protocol_holdoff_samples_ =
				(uint64_t)max(trigger_setup_.protocol_holdoff_ms, 0) *
				cur_samplerate_ / 1000;

			if (soft_before_samples_ + soft_after_samples_ > capacity) {
				error_handler(tr("The memory buffer is too small for the "
					"trigger's before and after durations."));
				return;
			}

			if (trigger_setup_.kind == TriggerSetupPulse) {
				data::PulseTrigger pulse;
				pulse.channel = max(trigger_setup_.pulse_channel, 0);
				pulse.high = trigger_setup_.pulse_high;
				pulse.min_samples = (uint64_t)std::ceil(
					max(trigger_setup_.pulse_min_us, 0.0) * cur_samplerate_ / 1e6);
				pulse.max_samples = (uint64_t)std::floor(
					max(trigger_setup_.pulse_max_us, 0.0) * cur_samplerate_ / 1e6);
				if ((trigger_setup_.pulse_max_us > 0) && (pulse.max_samples == 0))
					pulse.max_samples = 1;

				const string linked = trigger_conditions(
					trigger_setup_.pulse_linked, 0);
				for (size_t i = 0; i < linked.size(); i++)
					if ((linked[i] == '0') || (linked[i] == '1'))
						pulse.linked.emplace_back(i, linked[i] == '1');

				pulse_evaluator_.reset(new data::PulseTriggerEvaluator(pulse));
			} else {
				bool decoder_found = false;
				for (const shared_ptr<data::SignalBase> &base : signalbases_)
					if (base->is_decode_signal() &&
						(base->name() == trigger_setup_.protocol_signal))
						decoder_found = true;

				if (!decoder_found || trigger_setup_.protocol_text.isEmpty()) {
					error_handler(tr("The protocol trigger needs a decoder "
						"and a text to look for."));
					return;
				}
			}
		}

		if (!device_->set_continuous(true)) {
			error_handler(tr("The device cannot capture continuously, "
				"which loop mode and software triggers need."));
			pulse_evaluator_.reset();
			return;
		}

		loop_capacity_ = capacity;
		if (software_trigger)
			soft_trigger_kind_ = trigger_setup_.kind;
	} else if (!file_device)
		memory_limit_samples_ = memory_samples;

	const backend::TriggerSpec saved_trigger = device_->trigger();
	const bool trigger_ignored = (ignore_trigger_ || software_trigger) &&
		!saved_trigger.empty();

	const auto finish = [&]() {
		try {
			if (trigger_ignored)
				device_->set_trigger(saved_trigger);
			if (continuous)
				device_->set_continuous(false);
		} catch (Error& e) {
			qWarning() << "Restoring the device after the capture failed:" << e.what();
		}
	};

	try {
		if (trigger_ignored)
			device_->set_trigger(backend::TriggerSpec());
	} catch (Error& e) {
		error_handler(e.what());
		finish();
		return;
	}

	while (true) {
		frame_began_ = false;

		try {
			device_->start();
		} catch (Error& e) {
			error_handler(e.what());
			finish();
			return;
		}

		set_capture_state((device_->trigger().empty() && !soft_trigger_kind_) ?
			Running : AwaitingTrigger);

		try {
			device_->run();
		} catch (Error& e) {
			error_handler(e.what());
			set_capture_state(Stopped);
			finish();
			return;
		} catch (QString& e) {
			error_handler(e);
			set_capture_state(Stopped);
			finish();
			return;
		}

		if ((mode != CollectRepetitive) || stop_requested_ || out_of_memory_ ||
			software_trigger || memory_limit_reached_ || decoder_behind_)
			break;

		std::unique_lock<mutex> lock(repeat_mutex_);
		if (repeat_cond_.wait_for(lock,
			std::chrono::milliseconds(repeat_interval_ms_),
			[this]() { return stop_requested_.load(); }))
			break;
	}

	finish();

	finish_software_capture(file_device);

	set_capture_state(Stopped);

	// Confirm that SR_DF_END was received
	if (cur_logic_segment_)
		qDebug() << "WARNING: SR_DF_END was not received.";
#endif

	// Optimize memory usage
	free_unused_memory();

	// We now have unsaved data unless we just "captured" from a file
	if (device_->kind() == backend::DeviceKind::Hardware)
		data_saved_ = false;

	if (out_of_memory_)
		error_handler(tr("Out of memory, acquisition stopped."));
	if (memory_limit_reached_)
		error_handler(tr("The memory buffer limit was reached, "
			"acquisition stopped."));
	if (decoder_behind_)
		error_handler(tr("A decoder could not keep up with the capture, "
			"acquisition stopped."));
}

void Session::finish_software_capture(bool file_device)
{
	const int kind = soft_trigger_kind_;
	soft_trigger_kind_ = 0;
	pulse_evaluator_.reset();

	if (file_device || (highest_segment_id_ != 0) || (cur_samplerate_ == 0))
		return;

	uint64_t sample_count = 0;
	for (const shared_ptr<data::SignalData> &d : all_signal_data_)
		sample_count = max(sample_count, d->max_sample_count());

	if (kind && soft_triggered_) {
		const uint64_t trigger = soft_trigger_sample_;
		const uint64_t start = (trigger > soft_before_samples_) ?
			(trigger - soft_before_samples_) : 0;
		const uint64_t kept_start =
			keep_sample_range(start, trigger + soft_after_samples_);

		const util::Timestamp timestamp =
			util::Timestamp(max(trigger, kept_start) - kept_start) / cur_samplerate_;
		trigger_list_.emplace_back(0, timestamp);
		trigger_event(0, timestamp);
	} else if (kind) {
		// Ended before the trigger fired: everything the ring buffer holds
		// is kept, in a plain segment. The ring counts its samples from the
		// start of the capture, not from the oldest one it still holds, so
		// once it had wrapped, readers disagreed about where time 0 is.
		keep_sample_range(0, sample_count);
	} else if ((trim_after_stop_ms_ > 0) && trigger_list_.empty()) {
		const uint64_t wanted =
			(uint64_t)trim_after_stop_ms_ * cur_samplerate_ / 1000;
		if (sample_count > wanted)
			keep_sample_range(sample_count - wanted, sample_count);
	}
}

uint64_t Session::keep_sample_range(uint64_t start_sample, uint64_t end_sample,
	uint64_t second_start, uint64_t second_end)
{
	static const uint64_t CopyBlock = 1 << 20;

	lock_guard<recursive_mutex> lock(data_mutex_);

	uint64_t kept_start = start_sample;
	uint64_t kept_count = 0;

	if (logic_data_ && (logic_data_->logic_segments().size() == 1)) {
		const shared_ptr<data::LogicSegment> old = logic_data_->logic_segments().front();
		const uint64_t first = max(start_sample, old->first_sample());
		const uint64_t last = std::min(end_sample, old->get_sample_count());
		kept_start = first;

		shared_ptr<data::LogicSegment> kept = make_shared<data::LogicSegment>(
			*logic_data_, 0, old->unit_size(), old->samplerate(), 0);
		logic_data_->clear();
		logic_data_->push_segment(kept);

		vector<uint8_t> block(CopyBlock * old->unit_size());
		for (uint64_t i = first; i < last; i += CopyBlock) {
			const uint64_t count = std::min(CopyBlock, last - i);
			old->get_samples(i, i + count, block.data());
			kept->append_payload(block.data(), count * old->unit_size());
		}
		const uint64_t second_last = std::min(second_end, old->get_sample_count());
		for (uint64_t i = max(second_start, last); i < second_last; i += CopyBlock) {
			const uint64_t count = std::min(CopyBlock, second_last - i);
			old->get_samples(i, i + count, block.data());
			kept->append_payload(block.data(), count * old->unit_size());
		}
		kept->set_complete();
		kept_count = max(kept_count, kept->get_sample_count());
	}

	for (const shared_ptr<data::SignalBase> &base : signalbases_) {
		if ((base->type() != data::SignalBase::AnalogChannel) || !base->analog_data())
			continue;

		const shared_ptr<data::Analog> analog = base->analog_data();
		if (analog->analog_segments().size() != 1)
			continue;

		const shared_ptr<data::AnalogSegment> old = analog->analog_segments().front();
		const uint64_t first = max(start_sample, old->first_sample());
		const uint64_t last = std::min(end_sample, old->get_sample_count());
		if (!logic_data_ || logic_data_->logic_segments().empty())
			kept_start = first;

		shared_ptr<data::AnalogSegment> kept = make_shared<data::AnalogSegment>(
			*analog, 0, old->samplerate(), 0);
		analog->clear();
		analog->push_segment(kept);

		vector<float> block(CopyBlock);
		for (uint64_t i = first; i < last; i += CopyBlock) {
			const uint64_t count = std::min(CopyBlock, last - i);
			old->get_samples(i, i + count, block.data());
			kept->append_interleaved_samples(block.data(), count, 1);
		}
		const uint64_t second_last = std::min(second_end, old->get_sample_count());
		for (uint64_t i = max(second_start, last); i < second_last; i += CopyBlock) {
			const uint64_t count = std::min(CopyBlock, second_last - i);
			old->get_samples(i, i + count, block.data());
			kept->append_interleaved_samples(block.data(), count, 1);
		}
		kept->set_complete();
		kept_count = max(kept_count, kept->get_sample_count());
	}

	segment_sample_count_[0] = kept_count;
	data_received();

	return kept_start;
}

shared_ptr<backend::ConfigItem> Session::find_option(const string &identifier,
	const shared_ptr<Channel> &channel) const
{
	if (!device_ || !device_->is_valid())
		return nullptr;

	if (!channel) {
		for (const shared_ptr<backend::ConfigItem> &item : device_->config_items())
			if (item->identifier() == identifier)
				return item;
		return nullptr;
	}

	for (const shared_ptr<backend::ChannelGroup> &group : device_->channel_groups()) {
		const auto channels = group->channels();
		if (std::find(channels.begin(), channels.end(), channel) == channels.end())
			continue;
		for (const shared_ptr<backend::ConfigItem> &item : group->config_items())
			if (item->identifier() == identifier)
				return item;
	}

	return nullptr;
}

bool Session::capture_frame(QString &error)
{
	const CollectMode saved_mode = collect_mode_;
	collect_mode_ = CollectSingle;

	QString capture_error;
	start_capture([&](QString message) { capture_error = message; });
	if (sampling_thread_.joinable())
		sampling_thread_.join();

	collect_mode_ = saved_mode;

	if (!capture_error.isEmpty()) {
		error = capture_error;
		return false;
	}

	return true;
}

bool Session::auto_set(QString &error)
{
	if (!device_ || !device_->is_valid() ||
		!device_->capabilities().count(backend::Capability::AnalogTrigger)) {
		error = tr("The device has no oscilloscope settings to adjust.");
		return false;
	}

	struct Entry
	{
		shared_ptr<data::SignalBase> signal;
		shared_ptr<backend::ConfigItem> vdiv;
		vector<uint64_t> values;
		double units_per_volt;
	};

	vector<Entry> entries;
	for (const shared_ptr<data::SignalBase> &base : signalbases_) {
		if ((base->type() != data::SignalBase::AnalogChannel) ||
			!base->enabled() || !base->channel())
			continue;

		const shared_ptr<backend::ConfigItem> vdiv =
			find_option("vdiv", base->channel());
		if (!vdiv || !vdiv->can_set())
			continue;

		Entry entry = {base, vdiv, {}, 1000.0};
		for (const auto &value : vdiv->named_values()) {
			double number = 0;
			if (backend::numeric_value(value.first, number))
				entry.values.push_back((uint64_t)number);
		}
		if (entry.values.empty())
			continue;

		const shared_ptr<backend::ConfigItem> factor =
			find_option("probe_factor", base->channel());
		double factor_value = 1;
		if (factor && backend::numeric_value(factor->get(), factor_value) &&
			(factor_value > 0))
			entry.units_per_volt = 1000.0 / factor_value;

		entries.push_back(entry);
	}

	if (entries.empty()) {
		error = tr("No enabled channel has a vertical scale to adjust.");
		return false;
	}

	try {
		for (const Entry &entry : entries)
			entry.vdiv->set(backend::numeric_variant_like(entry.vdiv->get(),
				*std::max_element(entry.values.begin(), entry.values.end())));

		if (!capture_frame(error))
			return false;

		double shortest_period = 0;
		for (const Entry &entry : entries) {
			const auto &segments = entry.signal->analog_data()->analog_segments();
			if (segments.empty())
				continue;

			const shared_ptr<data::AnalogSegment> segment = segments.back();
			const uint64_t count = segment->get_sample_count();
			if (count == 0)
				continue;

			vector<float> samples(count);
			segment->get_samples(0, count, samples.data());
			const data::analogmeasure::Measurements m =
				data::analogmeasure::measure(samples.data(), samples.size(),
					segment->samplerate());
			if (!m.valid)
				continue;

			entry.vdiv->set(backend::numeric_variant_like(entry.vdiv->get(),
				data::autoset::choose_vdiv(entry.values, m.v_peak_to_peak,
					entry.units_per_volt)));

			if (m.has_period && ((shortest_period == 0) ||
				(m.period < shortest_period)))
				shortest_period = m.period;
		}

		const shared_ptr<backend::ConfigItem> timebase = find_option("timebase");
		if (timebase && timebase->can_set() && (shortest_period > 0))
			timebase->set(backend::numeric_variant_like(timebase->get(),
				data::autoset::choose_timebase(shortest_period, 10,
					10000000000ULL)));
	} catch (Error &e) {
		error = e.what();
		return false;
	}

	device_changed();

	return capture_frame(error);
}

bool Session::delete_samples(DeleteMode mode, const util::Timestamp &first,
	const util::Timestamp &second)
{
	if ((get_capture_state() != Stopped) || (highest_segment_id_ != 0))
		return false;

	uint64_t sample_count = 0;
	for (const shared_ptr<data::SignalData> &d : all_signal_data_)
		sample_count = max(sample_count, d->max_sample_count());
	if (sample_count == 0)
		return false;

	const double samplerate = get_samplerate();
	const auto to_sample = [&](const util::Timestamp &time) {
		const double sample = (time * samplerate).convert_to<double>();
		return (uint64_t)std::llround(
			std::min(std::max(sample, 0.0), (double)sample_count));
	};

	uint64_t start = 0, end = sample_count;
	if (mode == DeleteBefore)
		start = to_sample(first);
	else if (mode == DeleteAfter)
		end = to_sample(first);
	else {
		start = std::min(to_sample(first), to_sample(second));
		end = max(to_sample(first), to_sample(second));
	}

	if (mode == DeleteInside) {
		if ((start >= end) || ((start == 0) && (end == sample_count)))
			return false;

		const uint64_t first_sample = keep_sample_range(0, start, end, sample_count);
		const util::Timestamp cut_start =
			util::Timestamp(max(start, first_sample) - first_sample) / samplerate;
		const util::Timestamp cut_length =
			util::Timestamp(end - start) / samplerate;

		vector< pair<uint32_t, util::Timestamp> > kept_triggers;
		for (const pair<uint32_t, util::Timestamp> &entry : trigger_list_) {
			if (entry.second < cut_start)
				kept_triggers.push_back(entry);
			else if (entry.second >= cut_start + cut_length)
				kept_triggers.emplace_back(entry.first, entry.second - cut_length);
		}
		trigger_list_ = kept_triggers;

		data_saved_ = false;
		samples_cut(cut_start, cut_length);

		return true;
	}

	if ((start >= end) || ((start == 0) && (end == sample_count)))
		return false;

	const uint64_t kept_start = keep_sample_range(start, end);
	const util::Timestamp removed = util::Timestamp(kept_start) / samplerate;
	const util::Timestamp kept_duration =
		util::Timestamp(end - kept_start) / samplerate;

	vector< pair<uint32_t, util::Timestamp> > triggers;
	for (const pair<uint32_t, util::Timestamp> &entry : trigger_list_) {
		const util::Timestamp shifted = entry.second - removed;
		if ((shifted >= 0) && (shifted < kept_duration))
			triggers.emplace_back(entry.first, shifted);
	}
	trigger_list_ = triggers;

	data_saved_ = false;
	samples_deleted(removed);

	return true;
}

void Session::on_decoder_fell_behind()
{
	if (get_capture_state() == Stopped)
		return;

	decoder_behind_ = true;
	device_->stop();
}

void Session::on_protocol_annotations()
{
#ifdef ENABLE_DECODE
	if ((soft_trigger_kind_ != TriggerSetupProtocol) || soft_triggered_)
		return;

	const data::DecodeSignal *const signal =
		qobject_cast<data::DecodeSignal*>(sender());
	if (!signal || (signal->name() != trigger_setup_.protocol_signal))
		return;

	deque<const data::decode::Annotation*> annotations;
	signal->get_annotation_subset(annotations, 0, 0,
		std::numeric_limits<int64_t>::max());

	vector<data::AnnotationEvent> events;
	events.reserve(annotations.size());
	for (const data::decode::Annotation *annotation : annotations)
		events.push_back({annotation->start_sample(),
			annotation->longest_annotation().toStdString()});

	uint64_t trigger_sample = 0;
	if (!data::find_protocol_trigger(events,
		trigger_setup_.protocol_text.toStdString(), protocol_holdoff_samples_,
		trigger_sample))
		return;

	soft_trigger_sample_ = trigger_sample;
	soft_triggered_ = true;
	set_capture_state(Running);
#endif
}

void Session::free_unused_memory()
{
	for (const shared_ptr<data::SignalData>& data : all_signal_data_) {
		const vector< shared_ptr<data::Segment> > segments = data->segments();

		for (const shared_ptr<data::Segment>& segment : segments)
			segment->free_unused_memory();
	}
}

void Session::signal_new_segment()
{
	int new_segment_id = 0;

	if ((cur_logic_segment_ != nullptr) || !cur_analog_segments_.empty()) {

		// Determine new frame/segment number, assuming that all
		// signals have the same number of frames/segments
		if (cur_logic_segment_) {
			new_segment_id = logic_data_->get_segment_count() - 1;
		} else {
			shared_ptr<backend::Channel> any_channel =
				(*cur_analog_segments_.begin()).first;

			shared_ptr<data::SignalBase> base = signalbase_from_channel(any_channel);
			assert(base);

			shared_ptr<data::Analog> data(base->analog_data());
			assert(data);

			new_segment_id = data->get_segment_count() - 1;
		}
	}

	if (new_segment_id > highest_segment_id_) {
		highest_segment_id_ = new_segment_id;
		segment_sample_count_.emplace_back(0);
		new_segment(highest_segment_id_);
	}
}

void Session::signal_segment_completed()
{
	int segment_id = 0;

	for (const shared_ptr<data::SignalBase>& signalbase : signalbases_) {
		// We only care about analog and logic channels, not derived ones
		if (signalbase->type() == data::SignalBase::AnalogChannel) {
			segment_id = signalbase->analog_data()->get_segment_count() - 1;
			break;
		}

		if (signalbase->type() == data::SignalBase::LogicChannel) {
			segment_id = signalbase->logic_data()->get_segment_count() - 1;
			break;
		}
	}

	if (segment_id >= 0)
		segment_completed(segment_id);
}

#ifdef ENABLE_FLOW
bool Session::on_gst_bus_message(const Glib::RefPtr<Gst::Bus>& bus, const Glib::RefPtr<Gst::Message>& message)
{
	(void)bus;

	if ((message->get_source() == pipeline_) && \
		((message->get_message_type() == Gst::MESSAGE_EOS)))
		pipeline_done_cond_.notify_one();

	// TODO Also evaluate MESSAGE_STREAM_STATUS to receive error notifications

	return true;
}

Gst::FlowReturn Session::on_gst_new_sample()
{
	RefPtr<Gst::Sample> sample = sink_->pull_sample();
	RefPtr<Gst::Buffer> buf = sample->get_buffer();

	for (uint32_t block_id = 0; block_id < buf->n_memory(); block_id++) {
		RefPtr<Gst::Memory> buf_mem = buf->get_memory(block_id);
		Gst::MapInfo mapinfo;
		buf_mem->map(mapinfo, Gst::MAP_READ);

		try {
			append_logic((const uint8_t*)mapinfo.get_data(), buf->get_size(), 1);
		} catch (bad_alloc&) {
			out_of_memory_ = true;
			device_->stop();
			buf_mem->unmap(mapinfo);
			return Gst::FLOW_ERROR;
		}

		buf_mem->unmap(mapinfo);
	}

	return Gst::FLOW_OK;
}
#endif

void Session::feed_header()
{
	// Nothing to do here for now
}

void Session::feed_samplerate(uint64_t samplerate)
{
	cur_samplerate_ = samplerate;

	signals_changed();
}

void Session::feed_trigger()
{
	// The channel containing most samples should be most accurate
	uint64_t sample_count = 0;

	{
		for (const shared_ptr<pv::data::SignalData>& d : all_signal_data_) {
			assert(d);
			uint64_t temp_count = 0;

			const vector< shared_ptr<pv::data::Segment> > segments =
				d->segments();
			for (const shared_ptr<pv::data::Segment> &s : segments)
				temp_count += s->get_sample_count();

			if (temp_count > sample_count)
				sample_count = temp_count;
		}
	}

	uint32_t segment_id = 0;  // Default segment when no frames are used

	// If a frame began, we'd ideally be able to use the highest segment ID for
	// the trigger. However, as new segments are only created when logic or
	// analog data comes in, this doesn't work if the trigger appears right
	// after the beginning of the frame, before any sample data.
	// For this reason, we use highest segment ID + 1 if no sample data came in
	// yet and the highest segment ID otherwise.
	if (frame_began_) {
		segment_id = highest_segment_id_;
		if (!cur_logic_segment_ && (cur_analog_segments_.size() == 0))
			segment_id++;
	}

	// TODO Create timestamp from segment start time + segment's current sample count
	util::Timestamp timestamp = sample_count / get_samplerate();
	trigger_list_.emplace_back(segment_id, timestamp);
	trigger_event(segment_id, timestamp);
}

void Session::feed_frame_begin()
{
	if ((loop_capacity_ > 0) && (highest_segment_id_ >= 0)) {
		lock_guard<recursive_mutex> lock(data_mutex_);

		cur_logic_segment_.reset();
		cur_analog_segments_.clear();
		for (shared_ptr<data::SignalBase> sb : signalbases_)
			sb->clear_sample_data();

		highest_segment_id_ = -1;
		segment_sample_count_.clear();
		trigger_list_.clear();
	}

	frame_began_ = true;
}

void Session::feed_frame_end()
{
	if (!frame_began_)
		return;

	{
		lock_guard<recursive_mutex> lock(data_mutex_);

		if (cur_logic_segment_)
			cur_logic_segment_->set_complete();

		for (auto& entry : cur_analog_segments_) {
			shared_ptr<data::AnalogSegment> segment = entry.second;
			segment->set_complete();
		}

		cur_logic_segment_.reset();
		cur_analog_segments_.clear();
	}

	frame_began_ = false;

	signal_segment_completed();
}

void Session::feed_logic(const uint8_t *data, size_t data_size,
	unsigned int unit_size)
{
	try {
		if (glitch_widths_.empty()) {
			append_logic(data, data_size, unit_size);
			return;
		}

		if (!glitch_filter_)
			glitch_filter_.reset(new data::GlitchFilter(unit_size, glitch_widths_));

		vector<uint8_t> filtered;
		glitch_filter_->process(data, data_size / unit_size, filtered);
		if (!filtered.empty())
			append_logic(filtered.data(), filtered.size(), unit_size);
	} catch (bad_alloc&) {
		out_of_memory_ = true;
		device_->stop();
	}
}

void Session::feed_analog(const vector< shared_ptr<Channel> > &channels,
	const float *data, size_t num_samples)
{
	try {
		append_analog(channels, data, num_samples);
	} catch (bad_alloc&) {
		out_of_memory_ = true;
		device_->stop();
	}
}

void Session::append_logic(const uint8_t *data, size_t data_size,
	unsigned int unit_size)
{
	if (data_size == 0) {
		qDebug() << "WARNING: Received logic packet with 0 samples.";
		return;
	}

	if (unit_size > 8)
		throw QString(tr("Can't handle more than 64 logic channels."));

	if (!cur_samplerate_)
		try {
			cur_samplerate_ = device_->read_config(ConfigId::Samplerate);
		} catch (Error& e) {
			// Do nothing
		}

	lock_guard<recursive_mutex> lock(data_mutex_);

	if (!logic_data_) {
		// The only reason logic_data_ would not have been created is
		// if it was not possible to determine the signals when the
		// device was created.
		update_signals();
	}

	if (!cur_logic_segment_) {
		// This could be the first packet after a trigger
		if (!soft_trigger_kind_)
			set_capture_state(Running);

		// Create a new data segment
		cur_logic_segment_ = make_shared<data::LogicSegment>(
			*logic_data_, logic_data_->get_segment_count(),
			unit_size, cur_samplerate_, loop_capacity_);
		logic_data_->push_segment(cur_logic_segment_);

		signal_new_segment();
	}

	// A device may end its data inside device_->stop() below (libsigrok's
	// demo does), which releases cur_logic_segment_ while this call still
	// uses the segment; keep it for the rest of the call.
	const shared_ptr<data::LogicSegment> segment = cur_logic_segment_;
	const uint64_t first_sample = segment->get_sample_count();
	uint64_t sample_count = data_size / unit_size;

	// At the buffer limit the device is stopped, but only after the
	// samples that still fit are stored: a device that ends its data inside
	// stop() would otherwise complete the segment without them, and
	// decoders stop at the end of a complete segment.
	bool limit_stop = false;
	if (memory_limit_samples_ &&
		(first_sample + sample_count >= memory_limit_samples_)) {
		sample_count = (memory_limit_samples_ > first_sample) ?
			(memory_limit_samples_ - first_sample) : 0;
		if (!memory_limit_reached_) {
			memory_limit_reached_ = true;
			limit_stop = true;
		}
		if (sample_count == 0) {
			if (limit_stop)
				device_->stop();
			return;
		}
	}

	// Once a software trigger has fired, nothing past the samples it keeps
	// is stored: samples that still arrive after the stop would push the
	// oldest kept ones out of a buffer sized for exactly these.
	// A protocol trigger fires from the decoder, which may be past that
	// point already; the stop below is still sent then.
	if (soft_trigger_kind_ && soft_triggered_) {
		const uint64_t last = soft_trigger_sample_ + soft_after_samples_;
		sample_count = (first_sample < last) ?
			std::min(sample_count, last - first_sample) : 0;
	}

	if (sample_count > 0)
		segment->append_payload((void*)data, sample_count * unit_size);

	if (soft_trigger_kind_) {
		uint64_t trigger_sample = 0;
		if (pulse_evaluator_ && !soft_triggered_ &&
			pulse_evaluator_->feed(data, sample_count, unit_size, first_sample,
				trigger_sample)) {
			soft_trigger_sample_ = trigger_sample;
			soft_triggered_ = true;
			set_capture_state(Running);
		}

		if (soft_triggered_ && !soft_stop_sent_ &&
			(first_sample + sample_count >=
				soft_trigger_sample_ + soft_after_samples_)) {
			soft_stop_sent_ = true;
			device_->stop();
		}
	}

	segment_sample_count_[highest_segment_id_] =
		max(segment_sample_count_[highest_segment_id_], segment->get_sample_count());

	if (limit_stop)
		device_->stop();

	data_received();
}

void Session::append_analog(const vector< shared_ptr<Channel> > &channels,
	const float *data, size_t num_samples)
{
	if (num_samples == 0) {
		qDebug() << "WARNING: Received analog packet with 0 samples.";
		return;
	}

	if (!cur_samplerate_)
		try {
			cur_samplerate_ = device_->read_config(ConfigId::Samplerate);
		} catch (Error& e) {
			// Do nothing
		}

	lock_guard<recursive_mutex> lock(data_mutex_);

	bool sweep_beginning = false;

	if (signalbases_.empty())
		update_signals();

	const float *channel_data = data;
	for (auto& channel : channels) {
		shared_ptr<data::AnalogSegment> segment;

		// Try to get the segment of the channel
		const map< shared_ptr<Channel>, shared_ptr<data::AnalogSegment> >::
			iterator iter = cur_analog_segments_.find(channel);
		if (iter != cur_analog_segments_.end())
			segment = (*iter).second;
		else {
			// If no segment was found, this means we haven't
			// created one yet. i.e. this is the first packet
			// in the sweep containing this segment.
			sweep_beginning = true;

			// Find the analog data associated with the channel
			shared_ptr<data::SignalBase> base = signalbase_from_channel(channel);
			assert(base);

			shared_ptr<data::Analog> data(base->analog_data());
			assert(data);

			// Create a segment, keep it in the maps of channels
			segment = make_shared<data::AnalogSegment>(
				*data, data->get_segment_count(), cur_samplerate_, loop_capacity_);
			cur_analog_segments_[channel] = segment;

			// Push the segment into the analog data.
			data->push_segment(segment);

			signal_new_segment();
		}

		assert(segment);

		// Append the samples in the segment
		segment->append_interleaved_samples(channel_data++, num_samples,
			channels.size());

		if (memory_limit_samples_ && !memory_limit_reached_ &&
			(segment->get_sample_count() >= memory_limit_samples_)) {
			memory_limit_reached_ = true;
			device_->stop();
		}

		segment_sample_count_[highest_segment_id_] =
			max(segment_sample_count_[highest_segment_id_], segment->get_sample_count());
	}

	if (sweep_beginning) {
		// This could be the first packet after a trigger
		set_capture_state(Running);
	}

	data_received();
}

void Session::feed_end()
{
	// Strictly speaking, this is performed when a frame end marker was
	// received, so there's no point doing this again. However, not all
	// devices use frames, and for those devices, we need to do it here.
	if (glitch_filter_ && !logic_data_->logic_segments().empty()) {
		vector<uint8_t> remaining;
		glitch_filter_->flush(remaining);
		if (!remaining.empty())
			try {
				append_logic(remaining.data(), remaining.size(),
					logic_data_->logic_segments().back()->unit_size());
			} catch (bad_alloc&) {
				out_of_memory_ = true;
			}
	}

	lock_guard<recursive_mutex> lock(data_mutex_);

	if (cur_logic_segment_)
		cur_logic_segment_->set_complete();

	for (auto& entry : cur_analog_segments_) {
		shared_ptr<data::AnalogSegment> segment = entry.second;
		segment->set_complete();
	}

	cur_logic_segment_.reset();
	cur_analog_segments_.clear();
}

void Session::on_data_saved()
{
	data_saved_ = true;
}

#ifdef ENABLE_DECODE
void Session::on_new_decoders_selected(vector<const srd_decoder*> decoders)
{
	assert(decoders.size() > 0);

	shared_ptr<data::DecodeSignal> signal = add_decode_signal();

	if (signal)
		for (unsigned int i = 0; i < decoders.size(); i++) {
			const srd_decoder* d = decoders[i];
			signal->stack_decoder(d, !(i < decoders.size() - 1));
		}
}
#endif

} // namespace pv
