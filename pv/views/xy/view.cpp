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

#include "view.hpp"

#include <algorithm>

#include <QLabel>
#include <QMainWindow>
#include <QToolBar>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/data/spectrum.hpp>

using std::pair;
using std::shared_ptr;
using std::vector;

namespace pv {
namespace views {
namespace xy {

static const int RefreshInterval = 300;
static const uint64_t MaxPoints = 200000;

View::View(Session &session, bool is_main_view, QMainWindow *parent) :
	ViewBase(session, is_main_view, parent)
{
	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);

	plot_ = new analysis::PlotWidget(this);
	layout->addWidget(plot_);

	x_selector_ = new QComboBox(this);
	y_selector_ = new QComboBox(this);

	if (parent) {
		QToolBar *const toolbar = new QToolBar();
		toolbar->setContextMenuPolicy(Qt::PreventContextMenu);
		parent->addToolBar(toolbar);

		toolbar->addWidget(new QLabel(tr("X:")));
		toolbar->addWidget(x_selector_);
		toolbar->addWidget(new QLabel(tr("Y:")));
		toolbar->addWidget(y_selector_);
	}

	connect(x_selector_, SIGNAL(activated(int)), this, SLOT(on_settings_changed()));
	connect(y_selector_, SIGNAL(activated(int)), this, SLOT(on_settings_changed()));

	populate_sources();
	update_plot();

	connect(&refresh_timer_, SIGNAL(timeout()), this, SLOT(refresh()));
	refresh_timer_.start(RefreshInterval);
}

ViewType View::get_type() const
{
	return ViewTypeXY;
}

const analysis::PlotWidget* View::plot() const
{
	return plot_;
}

void View::populate_sources()
{
	const auto signals = analysis::analog_signals(session_);

	const auto fill = [&](QComboBox *selector, QString &source, size_t fallback) {
		selector->clear();
		for (const shared_ptr<data::SignalBase> &signal : signals)
			selector->addItem(signal->name(), signal->internal_name());

		int index = selector->findData(source);
		if ((index < 0) && !signals.empty()) {
			index = std::min(fallback, signals.size() - 1);
			source = selector->itemData(index).toString();
		}
		selector->setCurrentIndex(index);
	};

	fill(x_selector_, x_source_, 0);
	fill(y_selector_, y_source_, 1);
}

void View::set_sources(const QString &x_name, const QString &y_name)
{
	x_source_ = x_name;
	y_source_ = y_name;
	populate_sources();
	update_plot();
}

void View::signals_changed()
{
	ViewBase::signals_changed();

	populate_sources();
	update_plot();
}

void View::on_settings_changed()
{
	x_source_ = x_selector_->currentData().toString();
	y_source_ = y_selector_->currentData().toString();

	update_plot();
}

QString View::state_key() const
{
	QString key = x_source_ + ";" + y_source_;

	for (const QString &name : {x_source_, y_source_}) {
		const shared_ptr<data::SignalBase> signal =
			analysis::analog_signal_by_name(session_, name);
		uint64_t total = 0;
		if (signal && signal->analog_data() &&
			!signal->analog_data()->analog_segments().empty()) {
			const auto &segments = signal->analog_data()->analog_segments();
			total = segments[std::min((size_t)current_segment_,
				segments.size() - 1)]->get_sample_count();
		}
		key += ";" + QString::number(total);
	}

	return key;
}

void View::refresh()
{
	if (!isVisible())
		return;

	if (state_key() != last_state_key_)
		update_plot();
}

void View::update_plot()
{
	last_state_key_ = state_key();

	vector<float> x_samples, y_samples;
	double samplerate = 0;
	uint64_t x_total = 0, y_total = 0;

	const bool has_x = analysis::latest_samples(
		analysis::analog_signal_by_name(session_, x_source_), current_segment_,
		MaxPoints, x_samples, samplerate, x_total);
	const bool has_y = analysis::latest_samples(
		analysis::analog_signal_by_name(session_, y_source_), current_segment_,
		MaxPoints, y_samples, samplerate, y_total);

	if (!has_x || !has_y) {
		plot_->set_message(tr("Two analog signals are needed"));
		return;
	}

	const uint64_t common_total = std::min(x_total, y_total);
	const auto trim = [&](vector<float> &samples, uint64_t total) {
		const uint64_t excess = total - common_total;
		if (excess >= samples.size())
			samples.clear();
		else
			samples.resize(samples.size() - excess);
	};
	trim(x_samples, x_total);
	trim(y_samples, y_total);

	const size_t count = std::min(x_samples.size(), y_samples.size());
	if (count == 0) {
		plot_->set_message(tr("Two analog signals are needed"));
		return;
	}

	const vector< pair<float, float> > pairs = data::spectrum::pair_xy(
		x_samples.data() + (x_samples.size() - count), count,
		y_samples.data() + (y_samples.size() - count), count);

	vector<QPointF> points;
	points.reserve(pairs.size());
	double x_min = pairs.front().first, x_max = x_min;
	double y_min = pairs.front().second, y_max = y_min;

	for (const pair<float, float> &entry : pairs) {
		points.emplace_back(entry.first, entry.second);
		x_min = std::min(x_min, (double)entry.first);
		x_max = std::max(x_max, (double)entry.first);
		y_min = std::min(y_min, (double)entry.second);
		y_max = std::max(y_max, (double)entry.second);
	}

	const double x_margin = (x_max > x_min) ? ((x_max - x_min) * 0.05) : 0.5;
	const double y_margin = (y_max > y_min) ? ((y_max - y_min) * 0.05) : 0.5;

	plot_->set_data(points, x_min - x_margin, x_max + x_margin,
		y_min - y_margin, y_max + y_margin, "V", "V");
}

void View::save_settings(QSettings &settings) const
{
	ViewBase::save_settings(settings);

	settings.setValue("x_source", x_source_);
	settings.setValue("y_source", y_source_);
}

void View::restore_settings(QSettings &settings)
{
	ViewBase::restore_settings(settings);

	x_source_ = settings.value("x_source", x_source_).toString();
	y_source_ = settings.value("y_source", y_source_).toString();

	populate_sources();
	update_plot();
}

} // namespace xy
} // namespace views
} // namespace pv
