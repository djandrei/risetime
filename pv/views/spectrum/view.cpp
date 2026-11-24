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
#include <cmath>

#include <QLabel>
#include <QMainWindow>
#include <QToolBar>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/data/spectrum.hpp>

using std::shared_ptr;
using std::vector;

using pv::data::spectrum::Window;

namespace pv {
namespace views {
namespace spectrum {

static const int RefreshInterval = 300;

enum YMode {
	YModeDbv,
	YModeLinear
};

View::View(Session &session, bool is_main_view, QMainWindow *parent) :
	ViewBase(session, is_main_view, parent)
{
	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);

	plot_ = new analysis::PlotWidget(this);
	layout->addWidget(plot_);

	source_selector_ = new QComboBox(this);

	length_selector_ = new QComboBox(this);
	for (int power = 10; power <= 20; power++)
		length_selector_->addItem(QString::number(1 << power), 1 << power);
	length_selector_->setCurrentIndex(2);

	window_selector_ = new QComboBox(this);
	window_selector_->addItem(tr("Rectangle"), (int)Window::Rectangle);
	window_selector_->addItem(tr("Hann"), (int)Window::Hann);
	window_selector_->addItem(tr("Hamming"), (int)Window::Hamming);
	window_selector_->addItem(tr("Blackman"), (int)Window::Blackman);
	window_selector_->addItem(tr("Flat-top"), (int)Window::FlatTop);
	window_selector_->setCurrentIndex(1);

	ignore_dc_cb_ = new QCheckBox(tr("Ignore DC"), this);
	ignore_dc_cb_->setChecked(true);

	y_mode_selector_ = new QComboBox(this);
	y_mode_selector_->addItem(tr("dBV"), YModeDbv);
	y_mode_selector_->addItem(tr("Linear RMS"), YModeLinear);

	db_range_sb_ = new QSpinBox(this);
	db_range_sb_->setRange(20, 200);
	db_range_sb_->setSingleStep(10);
	db_range_sb_->setValue(100);
	db_range_sb_->setSuffix(tr(" dB"));

	if (parent) {
		QToolBar *const toolbar = new QToolBar();
		toolbar->setContextMenuPolicy(Qt::PreventContextMenu);
		parent->addToolBar(toolbar);

		toolbar->addWidget(new QLabel(tr("Signal:")));
		toolbar->addWidget(source_selector_);
		toolbar->addWidget(new QLabel(tr("Length:")));
		toolbar->addWidget(length_selector_);
		toolbar->addWidget(new QLabel(tr("Window:")));
		toolbar->addWidget(window_selector_);
		toolbar->addWidget(ignore_dc_cb_);
		toolbar->addWidget(y_mode_selector_);
		toolbar->addWidget(db_range_sb_);
	}

	connect(source_selector_, SIGNAL(activated(int)), this, SLOT(on_settings_changed()));
	connect(length_selector_, SIGNAL(activated(int)), this, SLOT(on_settings_changed()));
	connect(window_selector_, SIGNAL(activated(int)), this, SLOT(on_settings_changed()));
	connect(ignore_dc_cb_, SIGNAL(toggled(bool)), this, SLOT(on_settings_changed()));
	connect(y_mode_selector_, SIGNAL(activated(int)), this, SLOT(on_settings_changed()));
	connect(db_range_sb_, SIGNAL(valueChanged(int)), this, SLOT(on_settings_changed()));

	populate_sources();
	update_plot();

	connect(&refresh_timer_, SIGNAL(timeout()), this, SLOT(refresh()));
	refresh_timer_.start(RefreshInterval);
}

ViewType View::get_type() const
{
	return ViewTypeSpectrum;
}

const analysis::PlotWidget* View::plot() const
{
	return plot_;
}

void View::populate_sources()
{
	source_selector_->clear();
	for (const shared_ptr<data::SignalBase> &signal :
		analysis::analog_signals(session_))
		source_selector_->addItem(signal->name(), signal->internal_name());

	int index = source_selector_->findData(source_);
	if ((index < 0) && (source_selector_->count() > 0)) {
		index = 0;
		source_ = source_selector_->itemData(0).toString();
	}
	source_selector_->setCurrentIndex(index);
}

void View::set_source(const QString &internal_name)
{
	source_ = internal_name;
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
	source_ = source_selector_->currentData().toString();
	db_range_sb_->setEnabled(y_mode_selector_->currentData().toInt() == YModeDbv);

	update_plot();
}

QString View::state_key() const
{
	vector<float> samples;
	double samplerate = 0;
	uint64_t total = 0;

	const shared_ptr<data::SignalBase> signal =
		analysis::analog_signal_by_name(session_, source_);
	if (signal && signal->analog_data() &&
		!signal->analog_data()->analog_segments().empty()) {
		const auto &segments = signal->analog_data()->analog_segments();
		total = segments[std::min((size_t)current_segment_,
			segments.size() - 1)]->get_sample_count();
		samplerate = segments.front()->samplerate();
	}

	return QString("%1;%2;%3").arg(source_).arg(total).arg(samplerate);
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

	const shared_ptr<data::SignalBase> signal =
		analysis::analog_signal_by_name(session_, source_);

	vector<float> samples;
	double samplerate = 0;
	uint64_t total = 0;
	const uint64_t length = length_selector_->currentData().toULongLong();

	if (!analysis::latest_samples(signal, current_segment_, length, samples,
		samplerate, total) || (samples.size() < 2) || (samplerate <= 0)) {
		plot_->set_message(tr("No analog data"));
		return;
	}

	const data::spectrum::Spectrum spectrum = data::spectrum::compute(
		samples.data(), samples.size(), samplerate,
		(Window)window_selector_->currentData().toInt(),
		ignore_dc_cb_->isChecked());

	const bool dbv = (y_mode_selector_->currentData().toInt() == YModeDbv);

	vector<QPointF> points;
	points.reserve(spectrum.rms.size());
	double maximum = dbv ? -200.0 : 0.0;
	for (size_t k = 0; k < spectrum.rms.size(); k++) {
		const double value = dbv ?
			data::spectrum::to_dbv(spectrum.rms[k]) : spectrum.rms[k];
		maximum = std::max(maximum, value);
		points.emplace_back(k * spectrum.bin_width, value);
	}

	if (dbv) {
		const double top = std::ceil(maximum / 10.0) * 10.0;
		plot_->set_data(points, 0, samplerate / 2, top - db_range_sb_->value(),
			top, "Hz", "dBV");
	} else {
		plot_->set_data(points, 0, samplerate / 2, 0,
			(maximum > 0) ? (maximum * 1.1) : 1.0, "Hz", "V");
	}
}

void View::save_settings(QSettings &settings) const
{
	ViewBase::save_settings(settings);

	settings.setValue("source", source_);
	settings.setValue("length", length_selector_->currentData().toInt());
	settings.setValue("window", window_selector_->currentData().toInt());
	settings.setValue("ignore_dc", ignore_dc_cb_->isChecked());
	settings.setValue("y_mode", y_mode_selector_->currentData().toInt());
	settings.setValue("db_range", db_range_sb_->value());
}

void View::restore_settings(QSettings &settings)
{
	ViewBase::restore_settings(settings);

	source_ = settings.value("source", source_).toString();

	const auto select = [&](QComboBox *selector, const char *key) {
		if (!settings.contains(key))
			return;
		const int index = selector->findData(settings.value(key).toInt());
		if (index >= 0)
			selector->setCurrentIndex(index);
	};

	select(length_selector_, "length");
	select(window_selector_, "window");
	select(y_mode_selector_, "y_mode");
	ignore_dc_cb_->setChecked(settings.value("ignore_dc", true).toBool());
	db_range_sb_->setValue(settings.value("db_range", 100).toInt());

	populate_sources();
	update_plot();
}

} // namespace spectrum
} // namespace views
} // namespace pv
