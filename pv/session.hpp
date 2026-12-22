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

#ifndef PULSEVIEW_PV_SESSION_HPP
#define PULSEVIEW_PV_SESSION_HPP

#ifdef ENABLE_FLOW
#include <atomic>
#include <condition_variable>
#endif

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <glibmm/datetime.h>

#include <atomic>
#include <condition_variable>

#include <QObject>
#include <QSettings>
#include <QString>
#include <QElapsedTimer>

#ifdef ENABLE_FLOW
#include <gstreamermm.h>
#include <libsigrokflow/libsigrokflow.hpp>
#endif

#include "analysissetup.hpp"
#include "metadata_obj.hpp"
#include "backend/datasink.hpp"
#include "data/glitchfilter.hpp"
#include "data/softtrigger.hpp"
#include "util.hpp"
#include "views/viewbase.hpp"

using std::deque;
using std::function;
using std::map;
using std::mutex;
using std::recursive_mutex;
using std::shared_ptr;
using std::string;
using std::unordered_set;

#ifdef ENABLE_FLOW
using Glib::RefPtr;
using Gst::AppSink;
using Gst::Element;
using Gst::Pipeline;
#endif

struct srd_decoder;
struct srd_channel;


namespace pv {

class DeviceManager;

namespace data {
class Analog;
class AnalogSegment;
class DecodeSignal;
class Logic;
class LogicSegment;
class SignalBase;
class SignalData;
class SignalGroup;
}

namespace backend {
class Channel;
class ConfigItem;
class Device;
class FileFormat;
}

namespace toolbars {
class MainBar;
}

namespace views {
class ViewBase;
}

using pv::views::ViewType;

class Session : public QObject, public backend::DataSink
{
	Q_OBJECT

public:
	enum capture_state {
		Stopped,
		AwaitingTrigger,
		Running
	};

	/// The software (pulse or protocol) trigger of the last capture.
	struct SoftwareTrigger
	{
		bool fired = false;
		uint64_t sample = 0; ///< Where it fired, counted from the recording's start.
		uint64_t before = 0; ///< Samples it keeps before that sample, at most.
		uint64_t after = 0;  ///< Samples it keeps from that sample on.
	};

	enum DeleteMode {
		DeleteBefore,
		DeleteAfter,
		DeleteOutside,
		DeleteInside
	};

	enum CollectMode {
		CollectSingle,
		CollectRepetitive,
		CollectLoop
	};

public:
	Session(DeviceManager &device_manager, QString name);

	~Session();

	DeviceManager& device_manager();

	const DeviceManager& device_manager() const;

	shared_ptr<backend::Device> device() const;

	QString name() const;
	void set_name(QString name);

	QString save_path() const;
	void set_save_path(QString path);

	const vector< shared_ptr<views::ViewBase> > views() const;

	shared_ptr<views::ViewBase> main_view() const;
	shared_ptr<pv::toolbars::MainBar> main_bar() const;

	MeasureSetup& measure_setup();
	SearchSetup& search_setup();
	TriggerSetup& trigger_setup();

	void apply_trigger_setup();
	void set_main_bar(shared_ptr<pv::toolbars::MainBar> main_bar);

	/**
	 * Indicates whether the captured data was saved to disk already or not
	 */
	bool data_saved() const;

	/// True once stop_capture() was called for the current capture.
	bool stop_was_requested() const;

	/// Name of the automation token whose client controls this session;
	/// empty when the user controls it.
	QString automation_owner() const;
	void set_automation_owner(const QString &owner);

	void save_setup(QSettings &settings) const;
	void save_settings(QSettings &settings) const;
	void restore_setup(QSettings &settings);
	void restore_settings(QSettings &settings);

	/**
	 * Attempts to set device instance, may fall back to demo if needed
	 */
	void select_device(shared_ptr<backend::Device> device);

	/**
	 * Sets device instance that will be used in the next capture session.
	 */
	void set_device(shared_ptr<backend::Device> device);
	void set_default_device();

	void set_device_mode(int mode);

	std::shared_ptr<backend::ConfigItem> find_option(const std::string &identifier,
		const std::shared_ptr<backend::Channel> &channel = nullptr) const;

	bool auto_set(QString &error);
	bool using_file_device() const;

	void load_init_file(const string &file_name, const string &format,
		const string &setup_file_name);

	void load_file(QString file_name, QString setup_file_name = QString(),
		shared_ptr<backend::FileFormat> format = nullptr,
		const map<string, Glib::VariantBase> &options =
			map<string, Glib::VariantBase>());

	capture_state get_capture_state() const;
	void start_capture(function<void (const QString)> error_handler,
		bool ignore_trigger = false);

	CollectMode collect_mode() const;
	void set_collect_mode(CollectMode mode);

	/**
	 * A single capture on a hardware device records without the device's
	 * sample limit, from its start until it is stopped or the memory limit
	 * is reached. Used by automation's manual captures.
	 */
	void set_until_stopped(bool enable);

	int repeat_interval() const;
	void set_repeat_interval(int milliseconds);

	int memory_limit() const;
	void set_memory_limit(int megabytes);

	bool delete_samples(DeleteMode mode, const util::Timestamp &first,
		const util::Timestamp &second);

	int trim_after_stop() const;
	void set_trim_after_stop(int milliseconds);
	void stop_capture();

	double get_samplerate() const;
	Glib::DateTime get_acquisition_start_time() const;
	qint64 acquisition_start_microseconds() const;
	/// False for a file whose recording start is not known: the start
	/// time is then the time it was loaded.
	bool acquisition_start_known() const;

	QString capture_notes() const;
	void set_capture_notes(const QString &notes);

	uint32_t get_highest_segment_id() const;
	uint64_t get_segment_sample_count(uint32_t segment_id) const;

	vector<util::Timestamp> get_triggers(uint32_t segment_id) const;
	SoftwareTrigger software_trigger() const;

	void register_view(shared_ptr<views::ViewBase> view);
	void deregister_view(shared_ptr<views::ViewBase> view);
	bool has_view(shared_ptr<views::ViewBase> view);

	const vector< shared_ptr<data::SignalBase> > signalbases() const;
	uint32_t get_signal_count(data::SignalBase::ChannelType type) const;
	uint32_t get_next_signal_index(data::SignalBase::ChannelType type);

	void add_generated_signal(shared_ptr<data::SignalBase> signal);
	void remove_generated_signal(shared_ptr<data::SignalBase> signal);

#ifdef ENABLE_DECODE
	shared_ptr<data::DecodeSignal> add_decode_signal();

	void remove_decode_signal(shared_ptr<data::DecodeSignal> signal);
#endif

	bool all_segments_complete(uint32_t segment_id) const;

	MetadataObjManager* metadata_obj_manager();

private:
	void set_capture_state(capture_state state);

	void update_signals();

	shared_ptr<data::SignalBase> signalbase_from_channel(
		shared_ptr<backend::Channel> channel) const;

	void sample_thread_proc(function<void (const QString)> error_handler);

	void free_unused_memory();

	uint64_t keep_sample_range(uint64_t start_sample, uint64_t end_sample,
		uint64_t second_start = 0, uint64_t second_end = 0);
	bool capture_frame(QString &error);
	void finish_software_capture(bool file_device);

	void signal_new_segment();
	void signal_segment_completed();

#ifdef ENABLE_FLOW
	bool on_gst_bus_message(const Glib::RefPtr<Gst::Bus>& bus, const Glib::RefPtr<Gst::Message>& message);

	Gst::FlowReturn on_gst_new_sample();
#endif

	void feed_header() override;
	void feed_samplerate(uint64_t samplerate) override;
	void feed_trigger() override;
	void feed_frame_begin() override;
	void feed_frame_end() override;
	void feed_logic(const uint8_t *data, size_t data_size,
		unsigned int unit_size) override;
	void feed_analog(
		const vector< shared_ptr<backend::Channel> > &channels,
		const float *data, size_t num_samples) override;
	void feed_end() override;

	void append_logic(const uint8_t *data, size_t data_size,
		unsigned int unit_size);
	void append_analog(
		const vector< shared_ptr<backend::Channel> > &channels,
		const float *data, size_t num_samples);

Q_SIGNALS:
	void capture_state_changed(int state);
	void samples_deleted(pv::util::Timestamp removed_before);
	void samples_cut(pv::util::Timestamp cut_start, pv::util::Timestamp cut_length);
	void analysis_setup_restored();
	void device_changed();

	void signals_changed();

	void name_changed();

	void trigger_event(int segment_id, util::Timestamp location);

	void new_segment(int new_segment_id);
	void segment_completed(int segment_id);

	void data_received();

	void automation_owner_changed();

	void add_view(ViewType type, Session *session);
	void session_error_raised(const QString text, const QString info_text);

public Q_SLOTS:
	void on_data_saved();
	void on_decoder_fell_behind();
	void on_protocol_annotations();

#ifdef ENABLE_DECODE
	void on_new_decoders_selected(vector<const srd_decoder*> decoders);
#endif

private:
	bool shutting_down_;

	DeviceManager &device_manager_;
	shared_ptr<backend::Device> device_;
	QString default_name_, name_, save_path_;

	vector< shared_ptr<views::ViewBase> > views_;
	shared_ptr<pv::views::ViewBase> main_view_;

	shared_ptr<pv::toolbars::MainBar> main_bar_;

	CollectMode collect_mode_;
	bool until_stopped_ = false;
	int repeat_interval_ms_;
	bool ignore_trigger_;
	uint64_t loop_capacity_;
	int memory_limit_mb_;
	int trim_after_stop_ms_;
	uint64_t memory_limit_samples_;
	std::atomic<bool> memory_limit_reached_;
	std::atomic<bool> decoder_behind_;
	std::map<unsigned int, uint64_t> glitch_widths_;
	std::unique_ptr<data::GlitchFilter> glitch_filter_;
	std::atomic<int> soft_trigger_kind_;
	std::unique_ptr<data::PulseTriggerEvaluator> pulse_evaluator_;
	std::atomic<bool> soft_triggered_;
	std::atomic<uint64_t> soft_trigger_sample_;
	uint64_t soft_before_samples_;
	uint64_t soft_after_samples_;
	uint64_t protocol_holdoff_samples_;
	bool soft_stop_sent_;
	std::atomic<bool> stop_requested_;
	std::mutex repeat_mutex_;
	std::condition_variable repeat_cond_;

	MeasureSetup measure_setup_;
	SearchSetup search_setup_;
	TriggerSetup trigger_setup_;

	mutable mutex sampling_mutex_; //!< Protects access to capture_state_
	capture_state capture_state_;

	vector< shared_ptr<data::SignalBase> > signalbases_;
	unordered_set< shared_ptr<data::SignalData> > all_signal_data_;
	deque<data::SignalGroup*> signal_groups_;
	map<uint8_t, uint32_t> next_index_list_; // signal type -> index counter

	/// trigger_list_ contains pairs of <segment_id, timestamp> values
	vector< std::pair<uint32_t, util::Timestamp> > trigger_list_;

	mutable recursive_mutex data_mutex_;
	shared_ptr<data::Logic> logic_data_;
	uint64_t cur_samplerate_;
	shared_ptr<data::LogicSegment> cur_logic_segment_;
	map< shared_ptr<backend::Channel>, shared_ptr<data::AnalogSegment> >
		cur_analog_segments_;
	int32_t highest_segment_id_;
	vector<uint64_t> segment_sample_count_;

	std::thread sampling_thread_;

	bool out_of_memory_;
	bool data_saved_;
	QString automation_owner_;
	bool frame_began_;

	QElapsedTimer acq_time_;
	Glib::DateTime acq_start_time_;
	bool acq_start_known_;
	QString capture_notes_;

	MetadataObjManager metadata_obj_manager_;

#ifdef ENABLE_FLOW
	RefPtr<Pipeline> pipeline_;
	RefPtr<Element> source_;
	RefPtr<AppSink> sink_;

	mutable mutex pipeline_done_mutex_;
	mutable condition_variable pipeline_done_cond_;
	atomic<bool> pipeline_done_interrupt_;
#endif
};

} // namespace pv

#endif // PULSEVIEW_PV_SESSION_HPP
