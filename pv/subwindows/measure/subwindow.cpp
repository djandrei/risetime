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

#include "subwindow.hpp"

#include <limits>
#include <chrono>
#include <cmath>
#include <algorithm>

#include <QScrollArea>
#include <QCoreApplication>
#include <QPlainTextEdit>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/util.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/analogmeasure.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/views/trace/cursor.hpp>
#include <pv/views/trace/cursorpair.hpp>
#include <pv/data/logic.hpp>
#include <pv/extensions/extension.hpp>
#ifdef ENABLE_DECODE
#include <pv/extensions/measurementhost.hpp>
#endif
#include <pv/data/logicanalysis.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/views/trace/flag.hpp>
#include <pv/views/trace/view.hpp>

using std::dynamic_pointer_cast;
using std::shared_ptr;
using std::vector;

using pv::data::logicanalysis::EdgeType;

namespace pv {
namespace subwindows {
namespace measure {

static const int RefreshInterval = 300;
static const uint64_t MaxAnalogMeasureSamples = 4000000;

#ifdef ENABLE_DECODE
static const uint64_t MaxExtensionSamples = 1000000;

static QString extension_result_text(const extensions::MeasurementResult &result);
#endif

static QTableWidget* create_table(const QStringList &headers, QWidget *parent)
{
	QTableWidget *const table = new QTableWidget(0, headers.size(), parent);
	table->setHorizontalHeaderLabels(headers);
	table->horizontalHeader()->setSectionResizeMode(0,
		QHeaderView::ResizeToContents);
	table->horizontalHeader()->setStretchLastSection(true);
	table->verticalHeader()->hide();
	table->setMinimumHeight(110);
	table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	table->setSelectionBehavior(QAbstractItemView::SelectRows);
	table->setSelectionMode(QAbstractItemView::SingleSelection);
	return table;
}

static QComboBox* create_edge_type_selector(QWidget *parent)
{
	QComboBox *const selector = new QComboBox(parent);
	selector->addItem(SubWindow::tr("Rising"), (int)EdgeType::Rising);
	selector->addItem(SubWindow::tr("Falling"), (int)EdgeType::Falling);
	selector->addItem(SubWindow::tr("Either"), (int)EdgeType::Either);
	return selector;
}

static QString edge_type_name(int type)
{
	switch ((EdgeType)type) {
	case EdgeType::Rising: return SubWindow::tr("rising");
	case EdgeType::Falling: return SubWindow::tr("falling");
	default: return SubWindow::tr("any");
	}
}

SubWindow::SubWindow(Session &session, QWidget *parent) :
	SubWindowBase(session, parent)
{
	QVBoxLayout *const outer_layout = new QVBoxLayout(this);
	outer_layout->setContentsMargins(0, 0, 0, 0);
	QScrollArea *const scroll_area = new QScrollArea(this);
	scroll_area->setWidgetResizable(true);
	scroll_area->setFrameShape(QFrame::NoFrame);
	QWidget *const content = new QWidget(scroll_area);
	scroll_area->setWidget(content);
	outer_layout->addWidget(scroll_area);

	QVBoxLayout *const layout = new QVBoxLayout(content);

	QGroupBox *const distance_box = new QGroupBox(tr("Marker distances"), this);
	QVBoxLayout *const distance_layout = new QVBoxLayout(distance_box);
	QHBoxLayout *const distance_row = new QHBoxLayout();
	distance_first_ = new QComboBox(distance_box);
	distance_second_ = new QComboBox(distance_box);
	QPushButton *const distance_add = new QPushButton(tr("Add"), distance_box);
	QPushButton *const distance_remove = new QPushButton(tr("Remove"), distance_box);
	distance_row->addWidget(new QLabel(tr("From"), distance_box));
	distance_row->addWidget(distance_first_);
	distance_row->addWidget(new QLabel(tr("to"), distance_box));
	distance_row->addWidget(distance_second_);
	distance_row->addWidget(distance_add);
	distance_row->addWidget(distance_remove);
	distance_layout->addLayout(distance_row);
	distance_table_ = create_table({tr("Markers"), tr("Distance")}, distance_box);
	distance_layout->addWidget(distance_table_);
	layout->addWidget(distance_box);

	QGroupBox *const statistics_box = new QGroupBox(tr("Edge statistics"), this);
	QVBoxLayout *const statistics_layout = new QVBoxLayout(statistics_box);
	QHBoxLayout *const statistics_row = new QHBoxLayout();
	statistics_channel_ = new QComboBox(statistics_box);
	statistics_first_ = new QComboBox(statistics_box);
	statistics_second_ = new QComboBox(statistics_box);
	QPushButton *const statistics_add = new QPushButton(tr("Add"), statistics_box);
	QPushButton *const statistics_remove = new QPushButton(tr("Remove"), statistics_box);
	statistics_row->addWidget(statistics_channel_);
	statistics_row->addWidget(new QLabel(tr("from"), statistics_box));
	statistics_row->addWidget(statistics_first_);
	statistics_row->addWidget(new QLabel(tr("to"), statistics_box));
	statistics_row->addWidget(statistics_second_);
	statistics_row->addWidget(statistics_add);
	statistics_row->addWidget(statistics_remove);
	statistics_layout->addLayout(statistics_row);
	statistics_table_ = create_table({tr("Channel and range"), tr("Edges")},
		statistics_box);
	statistics_layout->addWidget(statistics_table_);
	layout->addWidget(statistics_box);

	QGroupBox *const edge_box = new QGroupBox(tr("Edge distance"), this);
	QVBoxLayout *const edge_layout = new QVBoxLayout(edge_box);
	QHBoxLayout *const edge_row = new QHBoxLayout();
	edge_first_channel_ = new QComboBox(edge_box);
	edge_first_type_ = create_edge_type_selector(edge_box);
	edge_second_channel_ = new QComboBox(edge_box);
	edge_second_type_ = create_edge_type_selector(edge_box);
	edge_start_ = new QComboBox(edge_box);
	QPushButton *const edge_add = new QPushButton(tr("Add"), edge_box);
	QPushButton *const edge_remove = new QPushButton(tr("Remove"), edge_box);
	edge_row->addWidget(edge_first_channel_);
	edge_row->addWidget(edge_first_type_);
	edge_row->addWidget(new QLabel(tr("to"), edge_box));
	edge_row->addWidget(edge_second_channel_);
	edge_row->addWidget(edge_second_type_);
	edge_row->addWidget(new QLabel(tr("after"), edge_box));
	edge_row->addWidget(edge_start_);
	edge_row->addWidget(edge_add);
	edge_row->addWidget(edge_remove);
	edge_layout->addLayout(edge_row);
	edge_table_ = create_table({tr("Edges"), tr("Distance")}, edge_box);
	edge_layout->addWidget(edge_table_);
	layout->addWidget(edge_box);

	QGroupBox *const analog_box = new QGroupBox(tr("Analog measurements"), this);
	QVBoxLayout *const analog_layout = new QVBoxLayout(analog_box);
	QHBoxLayout *const analog_row = new QHBoxLayout();
	analog_channel_ = new QComboBox(analog_box);
	QPushButton *const analog_add = new QPushButton(tr("Add"), analog_box);
	QPushButton *const analog_remove = new QPushButton(tr("Remove"), analog_box);
	analog_row->addWidget(analog_channel_, 1);
	analog_row->addWidget(analog_add);
	analog_row->addWidget(analog_remove);
	analog_layout->addLayout(analog_row);
	analog_table_ = create_table({tr("Channel"), tr("Values")}, analog_box);
	analog_table_->setWordWrap(true);
	analog_layout->addWidget(analog_table_);
	layout->addWidget(analog_box);

	QGroupBox *const range_box =
		new QGroupBox(tr("Range between the cursors (Shift-drag)"), this);
	QVBoxLayout *const range_layout = new QVBoxLayout(range_box);
	range_table_ = create_table({tr("Channel"), tr("Values")}, range_box);
	range_table_->setWordWrap(true);
	range_table_->setMinimumHeight(220);
	range_layout->addWidget(range_table_);
	layout->addWidget(range_box);

	QGroupBox *const extension_box =
		new QGroupBox(tr("Extension measurements"), this);
	QVBoxLayout *const extension_layout = new QVBoxLayout(extension_box);
	QHBoxLayout *const extension_row = new QHBoxLayout();
	extension_selector_ = new QComboBox(extension_box);
	extension_channel_ = new QComboBox(extension_box);
	QPushButton *const extension_add = new QPushButton(tr("Add"), extension_box);
	QPushButton *const extension_remove = new QPushButton(tr("Remove"), extension_box);
	extension_row->addWidget(extension_selector_, 1);
	extension_row->addWidget(extension_channel_, 1);
	extension_row->addWidget(extension_add);
	extension_row->addWidget(extension_remove);
	extension_layout->addLayout(extension_row);
	extension_table_ = create_table({tr("Measurement"), tr("Values")}, extension_box);
	extension_table_->setWordWrap(true);
	extension_layout->addWidget(extension_table_);
	layout->addWidget(extension_box);
#ifdef ENABLE_DECODE
	for (const extensions::Extension &extension :
		extensions::discover(extensions::all_roots()))
		if ((extension.type == extensions::TypeMeasurement) &&
			extensions::is_enabled(extension.id))
			extension_selector_->addItem(extension.name, extension.id);
#else
	extension_box->setVisible(false);
#endif
	connect(extension_add, SIGNAL(clicked()),
		this, SLOT(on_add_extension_measurement()));
	connect(extension_remove, SIGNAL(clicked()),
		this, SLOT(on_remove_extension_measurement()));

	QGroupBox *const notes_box = new QGroupBox(tr("Capture notes"), this);
	QVBoxLayout *const notes_layout = new QVBoxLayout(notes_box);
	notes_ = new QPlainTextEdit(notes_box);
	notes_->setPlainText(session_.capture_notes());
	notes_layout->addWidget(notes_);
	layout->addWidget(notes_box);
	connect(notes_, SIGNAL(textChanged()), this, SLOT(on_notes_changed()));

	connect(analog_add, SIGNAL(clicked()), this, SLOT(on_add_analog_channel()));
	connect(analog_remove, SIGNAL(clicked()), this, SLOT(on_remove_analog_channel()));

	connect(distance_add, SIGNAL(clicked()), this, SLOT(on_add_marker_distance()));
	connect(distance_remove, SIGNAL(clicked()), this, SLOT(on_remove_marker_distance()));
	connect(statistics_add, SIGNAL(clicked()), this, SLOT(on_add_edge_statistics()));
	connect(statistics_remove, SIGNAL(clicked()), this, SLOT(on_remove_edge_statistics()));
	connect(edge_add, SIGNAL(clicked()), this, SLOT(on_add_edge_distance()));
	connect(edge_remove, SIGNAL(clicked()), this, SLOT(on_remove_edge_distance()));
	connect(&session_, SIGNAL(analysis_setup_restored()), this, SLOT(rebuild_tables()));

	populate_selectors();
	rebuild_tables();

	connect(&refresh_timer_, SIGNAL(timeout()), this, SLOT(refresh()));
	refresh_timer_.start(RefreshInterval);
}

int SubWindow::minimum_width() const
{
	return 420;
}

shared_ptr<views::trace::View> SubWindow::trace_view() const
{
	return dynamic_pointer_cast<views::trace::View>(session_.main_view());
}

bool SubWindow::marker_sample(const QString &marker, uint64_t &sample) const
{
	const shared_ptr<views::trace::View> view = trace_view();
	if (!view)
		return false;

	const double samplerate = session_.get_samplerate();

	for (const shared_ptr<views::trace::Flag> &flag : view->flags()) {
		if (flag->get_text() != marker)
			continue;

		const double time = flag->time().convert_to<double>();
		sample = (time <= 0) ? 0 : (uint64_t)(time * samplerate + 0.5);
		return true;
	}

	return false;
}

shared_ptr<data::LogicSegment> SubWindow::logic_segment(const QString &channel,
	int &index) const
{
	const shared_ptr<views::trace::View> view = trace_view();
	const uint32_t segment_id = view ? view->current_segment() : 0;

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
		if ((base->type() != data::SignalBase::LogicChannel) ||
			(base->internal_name() != channel) || !base->logic_data())
			continue;

		const auto &segments = base->logic_data()->logic_segments();
		if (segment_id >= segments.size())
			return nullptr;

		index = base->index();
		return segments[segment_id];
	}

	return nullptr;
}

QString SubWindow::channel_label(const QString &channel) const
{
	for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
		if (base->internal_name() == channel)
			return base->name();

	return channel;
}

QString SubWindow::marker_distance_text(const MarkerDistanceSetup &setup) const
{
	uint64_t first = 0, second = 0;
	if (!marker_sample(setup.first_marker, first) ||
		!marker_sample(setup.second_marker, second))
		return tr("Marker missing");

	const double samplerate = session_.get_samplerate();
	const uint64_t samples = (second > first) ? (second - first) : (first - second);

	return tr("%1 (%2 samples)").arg(
		pv::util::format_time_si(pv::util::Timestamp(samples / samplerate),
			pv::util::SIPrefix::unspecified, 6, "s", false),
		QString::number(samples));
}

QString SubWindow::edge_statistics_text(const EdgeStatisticsSetup &setup) const
{
	uint64_t first = 0, second = 0;
	if (!marker_sample(setup.first_marker, first) ||
		!marker_sample(setup.second_marker, second))
		return tr("Marker missing");

	int index = 0;
	const shared_ptr<data::LogicSegment> segment =
		logic_segment(setup.channel, index);
	if (!segment || (segment->get_sample_count() == 0))
		return tr("No data");

	try {
		const data::logicanalysis::EdgeCount count =
			data::logicanalysis::count_edges(*segment, index,
				std::min(first, second), std::max(first, second));

		return tr("%1 rising, %2 falling, %3 total").arg(
			QString::number(count.rising), QString::number(count.falling),
			QString::number(count.rising + count.falling));
	} catch (data::DiscardedSamples&) {
		return tr("No data");
	}
}

QString SubWindow::edge_distance_text(const EdgeDistanceSetup &setup) const
{
	uint64_t start = 0;
	if (!setup.start_marker.isEmpty() &&
		!marker_sample(setup.start_marker, start))
		return tr("Marker missing");

	int first_index = 0, second_index = 0;
	const shared_ptr<data::LogicSegment> first_segment =
		logic_segment(setup.first_channel, first_index);
	const shared_ptr<data::LogicSegment> second_segment =
		logic_segment(setup.second_channel, second_index);
	if (!first_segment || (first_segment != second_segment) ||
		(first_segment->get_sample_count() == 0))
		return tr("No data");

	try {
		const data::logicanalysis::EdgeDistance distance =
			data::logicanalysis::edge_distance(*first_segment,
				first_index, (EdgeType)setup.first_type,
				second_index, (EdgeType)setup.second_type, start);

		if (!distance.valid)
			return tr("No such edges");

		const double samplerate = session_.get_samplerate();
		const uint64_t samples = distance.second_edge - distance.first_edge;

		return tr("%1 (%2 samples, from sample %3)").arg(
			pv::util::format_time_si(pv::util::Timestamp(samples / samplerate),
				pv::util::SIPrefix::unspecified, 6, "s", false),
			QString::number(samples), QString::number(distance.first_edge));
	} catch (data::DiscardedSamples&) {
		return tr("No data");
	}
}

QString SubWindow::range_measurement_text(const QString &channel,
	uint64_t range_start, uint64_t range_end) const
{
	for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
		if ((base->internal_name() == channel) &&
			(base->type() == data::SignalBase::AnalogChannel))
			return analog_measurement_text(channel, true, range_start, range_end);

	int index = 0;
	const shared_ptr<data::LogicSegment> segment = logic_segment(channel, index);
	if (!segment || (segment->get_sample_count() == 0))
		return tr("No data");

	try {
		const double samplerate = segment->samplerate();
		const data::logicanalysis::RangeMetrics m =
			data::logicanalysis::range_metrics(*segment, index, range_start,
				range_end, samplerate);
		if (!m.valid)
			return tr("No data");

		const auto time = [&](uint64_t samples) {
			return pv::util::format_time_si(
				pv::util::Timestamp(samples) / samplerate,
				pv::util::SIPrefix::unspecified, 4, "s", false);
		};

		QStringList lines;
		lines << tr("%1 rising, %2 falling").arg(m.edges.rising).arg(m.edges.falling);
		if (m.has_frequency)
			lines << tr("Frequency %1").arg(pv::util::format_value_si(m.frequency,
				pv::util::SIPrefix::unspecified, 4, "Hz", false));
		lines << tr("High %1 %").arg(m.duty_cycle * 100, 0, 'f', 2);
		if (m.max_high > 0)
			lines << tr("High pulses %1 to %2").arg(time(m.min_high), time(m.max_high));
		if (m.max_low > 0)
			lines << tr("Low pulses %1 to %2").arg(time(m.min_low), time(m.max_low));

		return lines.join("\n");
	} catch (data::DiscardedSamples&) {
		return tr("No data");
	}
}

QString SubWindow::analog_measurement_text(const QString &channel,
	bool use_range, uint64_t range_start, uint64_t range_end) const
{
	const shared_ptr<views::trace::View> view = trace_view();
	const uint32_t segment_id = view ? view->current_segment() : 0;

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
		if ((base->type() != data::SignalBase::AnalogChannel) ||
			(base->internal_name() != channel) || !base->analog_data())
			continue;

		const auto &segments = base->analog_data()->analog_segments();
		if (segment_id >= segments.size())
			return tr("No data");

		const shared_ptr<data::AnalogSegment> segment = segments[segment_id];
		const uint64_t count = use_range ?
			std::min(range_end, segment->get_sample_count()) :
			segment->get_sample_count();
		const uint64_t first = std::max(
			std::max(segment->first_sample(), use_range ? range_start : (uint64_t)0),
			(count > MaxAnalogMeasureSamples) ?
				(count - MaxAnalogMeasureSamples) : (uint64_t)0);
		if (count <= first)
			return tr("No data");

		vector<float> samples(count - first);
		try {
			segment->get_samples(first, count, samples.data());
		} catch (data::DiscardedSamples&) {
			return tr("No data");
		}

		const data::analogmeasure::Measurements m =
			data::analogmeasure::measure(samples.data(), samples.size(),
				segment->samplerate());
		if (!m.valid)
			return tr("No data");

		const data::analogmeasure::UnitMapping &mapping = base->unit_mapping();
		const QString unit = mapping.unit_name();

		const auto level = [&](double value) {
			return QString("%1 %2").arg(mapping.map(value), 0, 'g', 5).arg(unit);
		};
		const auto span = [&](double value) {
			return QString("%1 %2").arg(mapping.map_difference(value), 0, 'g', 5)
				.arg(unit);
		};
		const auto time = [](double seconds) {
			return pv::util::format_time_si(pv::util::Timestamp(seconds),
				pv::util::SIPrefix::unspecified, 4, "s", false);
		};

		QStringList lines;
		lines << tr("Vmax %1, Vmin %2, Vp-p %3").arg(level(m.v_max),
			level(m.v_min), span(m.v_peak_to_peak));
		lines << tr("Vmean %1, Vrms %2").arg(level(m.v_mean),
			span(m.v_rms));
		if (m.has_levels) {
			lines << tr("Vhigh %1, Vlow %2, amplitude %3").arg(level(m.v_high),
				level(m.v_low), span(m.v_amplitude));
			lines << tr("Overshoot +%1 %, -%2 %")
				.arg(m.positive_overshoot, 0, 'f', 1)
				.arg(m.negative_overshoot, 0, 'f', 1);
		}
		if (m.has_period) {
			lines << tr("Frequency %1, period %2").arg(
				pv::util::format_value_si(m.frequency,
					pv::util::SIPrefix::unspecified, 4, "Hz", false),
				time(m.period));
			lines << tr("Width +%1, -%2").arg(time(m.positive_width),
				time(m.negative_width));
			lines << tr("Duty +%1 %, -%2 %").arg(m.positive_duty, 0, 'f', 2)
				.arg(m.negative_duty, 0, 'f', 2);
		}
		lines << tr("Pulses %1, burst width %2").arg(m.pulse_count)
			.arg(time(m.burst_width));
		if (m.has_rise_time || m.has_fall_time)
			lines << tr("Rise time %1, fall time %2").arg(
				m.has_rise_time ? time(m.rise_time) : tr("n/a"),
				m.has_fall_time ? time(m.fall_time) : tr("n/a"));

		return lines.join("\n");
	}

	return tr("No data");
}

QString SubWindow::state_key() const
{
	QString key;

	const shared_ptr<views::trace::View> view = trace_view();
	if (view) {
		key += QString::number(view->current_segment()) + ";";
		if (view->cursors_shown())
			key += QString::number(
				view->cursors()->first()->time().convert_to<double>(), 'g', 17) + "~" +
				QString::number(
				view->cursors()->second()->time().convert_to<double>(), 'g', 17) + ";";
		for (const shared_ptr<views::trace::Flag> &flag : view->flags())
			key += flag->get_text() + "=" +
				QString::number(flag->time().convert_to<double>(), 'g', 17) + ";";
	}

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
		if ((base->type() != data::SignalBase::LogicChannel) || !base->logic_data())
			continue;

		key += base->internal_name() + ":" + base->name() + ":";
		for (const auto &segment : base->logic_data()->logic_segments())
			key += QString::number(segment->get_sample_count()) + ",";
		key += ";";
	}

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
		if ((base->type() != data::SignalBase::AnalogChannel) || !base->analog_data())
			continue;

		key += base->internal_name() + ":" + base->name() + ":" +
			base->unit_mapping().unit_name() + ":" +
			QString::number(base->unit_mapping().map(1.0)) + ":";
		for (const auto &segment : base->analog_data()->analog_segments())
			key += QString::number(segment->get_sample_count()) + ",";
		key += ";";
	}

	key += QString::number(session_.get_samplerate(), 'g', 17);

	return key;
}

void SubWindow::populate_selectors()
{
	QString key;
	QStringList markers;
	vector< std::pair<QString, QString> > channels;

	const shared_ptr<views::trace::View> view = trace_view();
	if (view)
		for (const shared_ptr<views::trace::Flag> &flag : view->flags())
			markers << flag->get_text();

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
		if (base->type() == data::SignalBase::LogicChannel)
			channels.emplace_back(base->name(), base->internal_name());

	vector< std::pair<QString, QString> > analog_channels;
	for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
		if (base->type() == data::SignalBase::AnalogChannel)
			analog_channels.emplace_back(base->name(), base->internal_name());

	key = markers.join("|") + "#";
	for (const auto &channel : channels)
		key += channel.first + "=" + channel.second + "|";
	key += "#";
	for (const auto &channel : analog_channels)
		key += channel.first + "=" + channel.second + "|";

	if (key == last_selector_key_)
		return;
	last_selector_key_ = key;

	const auto fill_markers = [&](QComboBox *selector, bool with_start) {
		const QString current = selector->currentData().toString();
		selector->clear();
		if (with_start)
			selector->addItem(tr("start of data"), QString());
		for (const QString &marker : markers)
			selector->addItem(marker, marker);
		const int index = selector->findData(current);
		if (index >= 0)
			selector->setCurrentIndex(index);
	};

	const auto fill_channels = [&](QComboBox *selector) {
		const QString current = selector->currentData().toString();
		selector->clear();
		for (const auto &channel : channels)
			selector->addItem(channel.first, channel.second);
		const int index = selector->findData(current);
		if (index >= 0)
			selector->setCurrentIndex(index);
	};

	fill_markers(distance_first_, false);
	fill_markers(distance_second_, false);
	fill_markers(statistics_first_, false);
	fill_markers(statistics_second_, false);
	fill_markers(edge_start_, true);

	fill_channels(statistics_channel_);
	fill_channels(edge_first_channel_);
	fill_channels(edge_second_channel_);

	const QString current_extension_channel =
		extension_channel_->currentData().toString();
	extension_channel_->clear();
	for (const auto &channel : channels)
		extension_channel_->addItem(channel.first, channel.second);
	for (const auto &channel : analog_channels)
		extension_channel_->addItem(channel.first, channel.second);
	const int extension_channel_index =
		extension_channel_->findData(current_extension_channel);
	if (extension_channel_index >= 0)
		extension_channel_->setCurrentIndex(extension_channel_index);

	const QString current_analog = analog_channel_->currentData().toString();
	analog_channel_->clear();
	for (const auto &channel : analog_channels)
		analog_channel_->addItem(channel.first, channel.second);
	const int analog_index = analog_channel_->findData(current_analog);
	if (analog_index >= 0)
		analog_channel_->setCurrentIndex(analog_index);
}

void SubWindow::rebuild_tables()
{
	const MeasureSetup &setup = session_.measure_setup();

	const auto set_row = [](QTableWidget *table, int row, const QString &label,
		const QString &value) {
		table->setItem(row, 0, new QTableWidgetItem(label));
		table->setItem(row, 1, new QTableWidgetItem(value));
	};

	distance_table_->setRowCount(setup.marker_distances.size());
	for (size_t i = 0; i < setup.marker_distances.size(); i++)
		set_row(distance_table_, i, tr("%1 to %2").arg(
			setup.marker_distances[i].first_marker,
			setup.marker_distances[i].second_marker),
			marker_distance_text(setup.marker_distances[i]));

	statistics_table_->setRowCount(setup.edge_statistics.size());
	for (size_t i = 0; i < setup.edge_statistics.size(); i++)
		set_row(statistics_table_, i, tr("%1, %2 to %3").arg(
			channel_label(setup.edge_statistics[i].channel),
			setup.edge_statistics[i].first_marker,
			setup.edge_statistics[i].second_marker),
			edge_statistics_text(setup.edge_statistics[i]));

	edge_table_->setRowCount(setup.edge_distances.size());
	for (size_t i = 0; i < setup.edge_distances.size(); i++) {
		const EdgeDistanceSetup &entry = setup.edge_distances[i];
		set_row(edge_table_, i, tr("%1 %2 to %3 %4 after %5").arg(
			channel_label(entry.first_channel), edge_type_name(entry.first_type),
			channel_label(entry.second_channel), edge_type_name(entry.second_type),
			entry.start_marker.isEmpty() ? tr("start of data") : entry.start_marker),
			edge_distance_text(entry));
	}

	analog_table_->setRowCount(setup.analog_channels.size());
	for (size_t i = 0; i < setup.analog_channels.size(); i++)
		set_row(analog_table_, i, channel_label(setup.analog_channels[i]),
			analog_measurement_text(setup.analog_channels[i]));
	analog_table_->resizeRowsToContents();

	const shared_ptr<views::trace::View> view = trace_view();
	vector< std::pair<QString, QString> > range_rows;
	if (view && view->cursors_shown()) {
		const double samplerate = session_.get_samplerate();
		const auto to_sample = [&](const pv::util::Timestamp &time) {
			return (uint64_t)std::llround(
				std::max((time * samplerate).convert_to<double>(), 0.0));
		};
		const uint64_t first = to_sample(view->cursors()->first()->time());
		const uint64_t second = to_sample(view->cursors()->second()->time());

		for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
			if (base->enabled() &&
				((base->type() == data::SignalBase::LogicChannel) ||
				(base->type() == data::SignalBase::AnalogChannel)))
				range_rows.emplace_back(base->name(), range_measurement_text(
					base->internal_name(), std::min(first, second),
					std::max(first, second)));
	}
	range_table_->setRowCount(range_rows.size());
	for (size_t i = 0; i < range_rows.size(); i++)
		set_row(range_table_, i, range_rows[i].first, range_rows[i].second);
	range_table_->resizeRowsToContents();

	if (notes_->toPlainText() != session_.capture_notes())
		notes_->setPlainText(session_.capture_notes());

	last_state_key_ = state_key();

#ifdef ENABLE_DECODE
	extension_table_->setRowCount(setup.extension_measurements.size());
	for (size_t i = 0; i < setup.extension_measurements.size(); i++) {
		const QString &extension_id = setup.extension_measurements[i].first;
		const QString &channel = setup.extension_measurements[i].second;
		ExtensionRow &row = extension_rows_[extension_id + "|" + channel];

		if ((row.state != last_state_key_) && !row.pending.valid()) {
			extensions::Extension extension;
			for (const extensions::Extension &candidate :
				extensions::discover(extensions::all_roots()))
				if (candidate.id == extension_id)
					extension = candidate;

			vector<float> analog;
			vector<uint8_t> digital;
			double samplerate = 0;
			if (extension.id.isEmpty()) {
				row.text = tr("The extension is not installed");
				row.state = last_state_key_;
			} else if (!extension_samples(channel, analog, digital, samplerate,
				&row.range_start) ||
				((extension.input == "analog") ? analog.empty() : digital.empty())) {
				row.text = tr("No data");
				row.state = last_state_key_;
			} else {
				row.pending_state = last_state_key_;
				row.channel = channel;
				const double range_start = row.range_start;
				row.pending = std::async(std::launch::async,
					[extension, analog, digital, samplerate, range_start]() {
						const extensions::MeasurementResult result =
							extensions::run_measurement(extension, analog, digital,
								samplerate);
						vector<data::SignalBase::RuleLine> lines;
						for (const extensions::MeasurementRule &rule : result.rules)
							lines.push_back({rule.type == "horizontal",
								(rule.type == "horizontal") ?
									rule.value : (range_start + rule.value),
								rule.label});
						return std::make_pair(extension_result_text(result), lines);
					});
			}
		}

		set_row(extension_table_, i, tr("%1, %2").arg(
			extension_selector_->itemText(extension_selector_->findData(extension_id)),
			channel_label(channel)),
			(row.state == last_state_key_) ? row.text : tr("Running..."));
	}
	extension_table_->resizeRowsToContents();
#endif
}

void SubWindow::refresh()
{
	if (!isVisible())
		return;

	populate_selectors();

	bool results_arrived = false;
	for (auto &entry : extension_rows_) {
		ExtensionRow &row = entry.second;
		if (row.pending.valid() && (row.pending.wait_for(
			std::chrono::seconds(0)) == std::future_status::ready)) {
			const auto outcome = row.pending.get();
			row.text = outcome.first;
			row.state = row.pending_state;
			for (const shared_ptr<data::SignalBase> &base : session_.signalbases())
				if (base->internal_name() == row.channel)
					base->set_rule_lines(outcome.second);
			if (trace_view())
				trace_view()->time_item_appearance_changed(false, true);
			results_arrived = true;
		}
	}

	if (results_arrived || (state_key() != last_state_key_))
		rebuild_tables();
}

void SubWindow::on_add_extension_measurement()
{
	if ((extension_selector_->count() == 0) || (extension_channel_->count() == 0))
		return;

	session_.measure_setup().extension_measurements.emplace_back(
		extension_selector_->currentData().toString(),
		extension_channel_->currentData().toString());
	rebuild_tables();
}

void SubWindow::on_remove_extension_measurement()
{
	auto &rows = session_.measure_setup().extension_measurements;
	const int row = extension_table_->currentRow();
	if ((row < 0) || (row >= (int)rows.size()))
		return;

	rows.erase(rows.begin() + row);
	rebuild_tables();
}

#ifdef ENABLE_DECODE
bool SubWindow::extension_samples(const QString &channel, vector<float> &analog,
	vector<uint8_t> &digital, double &samplerate, double *range_start_seconds) const
{
	const shared_ptr<views::trace::View> view = trace_view();
	const uint32_t segment_id = view ? view->current_segment() : 0;

	uint64_t range_start = 0;
	uint64_t range_end = std::numeric_limits<uint64_t>::max();
	if (view && view->cursors_shown()) {
		const double rate = session_.get_samplerate();
		const auto to_sample = [&](const pv::util::Timestamp &time) {
			return (uint64_t)std::llround(
				std::max((time * rate).convert_to<double>(), 0.0));
		};
		const uint64_t first = to_sample(view->cursors()->first()->time());
		const uint64_t second = to_sample(view->cursors()->second()->time());
		range_start = std::min(first, second);
		range_end = std::max(first, second);
	}

	try {
		for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
			if ((base->internal_name() != channel) ||
				(base->type() != data::SignalBase::AnalogChannel) ||
				!base->analog_data())
				continue;

			const auto &segments = base->analog_data()->analog_segments();
			if (segment_id >= segments.size())
				return false;

			const shared_ptr<data::AnalogSegment> segment = segments[segment_id];
			const uint64_t first = std::max(range_start, segment->first_sample());
			const uint64_t last = std::min(std::min(range_end,
				segment->get_sample_count()), first + MaxExtensionSamples);
			if (last <= first)
				return false;

			analog.resize(last - first);
			segment->get_samples(first, last, analog.data());
			samplerate = segment->samplerate();
			if (range_start_seconds)
				*range_start_seconds = first / samplerate;
			return true;
		}

		int index = 0;
		const shared_ptr<data::LogicSegment> segment = logic_segment(channel, index);
		if (!segment)
			return false;

		const uint64_t first = std::max(range_start, segment->first_sample());
		const uint64_t last = std::min(std::min(range_end,
			segment->get_sample_count()), first + MaxExtensionSamples);
		if (last <= first)
			return false;

		const unsigned int unit_size = segment->unit_size();
		vector<uint8_t> raw((last - first) * unit_size);
		segment->get_samples(first, last, raw.data());

		digital.resize(last - first);
		for (uint64_t i = 0; i < last - first; i++)
			digital[i] = (raw[i * unit_size + index / 8] >> (index % 8)) & 1;
		samplerate = segment->samplerate();
		if (range_start_seconds)
			*range_start_seconds = first / samplerate;
		return true;
	} catch (data::DiscardedSamples&) {
		return false;
	}
}

static QString extension_result_text(const extensions::MeasurementResult &result)
{
	if (!result.ok)
		return QCoreApplication::translate("pv::subwindows::measure::SubWindow",
			"Error: %1").arg(result.error);

	QStringList lines;
	for (const auto &metric : result.metrics)
		lines << QString("%1: %2").arg(metric.first)
			.arg(metric.second, 0, 'g', 6);
	for (const extensions::MeasurementRule &rule : result.rules)
		lines << QCoreApplication::translate("pv::subwindows::measure::SubWindow",
			"%1 line at %2 %3").arg(rule.type).arg(rule.value, 0, 'g', 6)
			.arg(rule.label);

	return lines.join("\n");
}

QString SubWindow::run_extension_measurement(const QString &extension_id,
	const QString &channel) const
{
	for (const extensions::Extension &extension :
		extensions::discover(extensions::all_roots())) {
		if (extension.id != extension_id)
			continue;

		vector<float> analog;
		vector<uint8_t> digital;
		double samplerate = 0;
		if (!extension_samples(channel, analog, digital, samplerate) ||
			((extension.input == "analog") ? analog.empty() : digital.empty()))
			return tr("No data");

		return extension_result_text(extensions::run_measurement(extension,
			analog, digital, samplerate));
	}

	return tr("The extension is not installed");
}
#endif

void SubWindow::on_signals_changed()
{
	populate_selectors();
	rebuild_tables();
}

void SubWindow::on_add_marker_distance()
{
	if ((distance_first_->count() == 0) || (distance_second_->count() == 0))
		return;

	session_.measure_setup().marker_distances.push_back({
		distance_first_->currentData().toString(),
		distance_second_->currentData().toString()});
	rebuild_tables();
}

void SubWindow::on_remove_marker_distance()
{
	auto &rows = session_.measure_setup().marker_distances;
	const int row = distance_table_->currentRow();
	if ((row < 0) || (row >= (int)rows.size()))
		return;

	rows.erase(rows.begin() + row);
	rebuild_tables();
}

void SubWindow::on_add_edge_statistics()
{
	if ((statistics_channel_->count() == 0) || (statistics_first_->count() == 0))
		return;

	session_.measure_setup().edge_statistics.push_back({
		statistics_channel_->currentData().toString(),
		statistics_first_->currentData().toString(),
		statistics_second_->currentData().toString()});
	rebuild_tables();
}

void SubWindow::on_remove_edge_statistics()
{
	auto &rows = session_.measure_setup().edge_statistics;
	const int row = statistics_table_->currentRow();
	if ((row < 0) || (row >= (int)rows.size()))
		return;

	rows.erase(rows.begin() + row);
	rebuild_tables();
}

void SubWindow::on_add_edge_distance()
{
	if (edge_first_channel_->count() == 0)
		return;

	session_.measure_setup().edge_distances.push_back({
		edge_first_channel_->currentData().toString(),
		edge_first_type_->currentData().toInt(),
		edge_second_channel_->currentData().toString(),
		edge_second_type_->currentData().toInt(),
		edge_start_->currentData().toString()});
	rebuild_tables();
}

void SubWindow::on_notes_changed()
{
	session_.set_capture_notes(notes_->toPlainText());
}

void SubWindow::on_add_analog_channel()
{
	if (analog_channel_->count() == 0)
		return;

	session_.measure_setup().analog_channels.push_back(
		analog_channel_->currentData().toString());
	rebuild_tables();
}

void SubWindow::on_remove_analog_channel()
{
	auto &rows = session_.measure_setup().analog_channels;
	const int row = analog_table_->currentRow();
	if ((row < 0) || (row >= (int)rows.size()))
		return;

	rows.erase(rows.begin() + row);
	rebuild_tables();
}

void SubWindow::on_remove_edge_distance()
{
	auto &rows = session_.measure_setup().edge_distances;
	const int row = edge_table_->currentRow();
	if ((row < 0) || (row >= (int)rows.size()))
		return;

	rows.erase(rows.begin() + row);
	rebuild_tables();
}

} // namespace measure
} // namespace subwindows
} // namespace pv
