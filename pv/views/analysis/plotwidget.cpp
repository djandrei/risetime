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

#include "plotwidget.hpp"

#include <cmath>
#include <algorithm>

#include <QApplication>
#include <QPainter>
#include <QPainterPath>

#include <pv/session.hpp>
#include <pv/data/analog.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/data/signalbase.hpp>

using std::shared_ptr;
using std::vector;

namespace pv {
namespace views {
namespace analysis {

static const int MarginLeft = 70;
static const int MarginRight = 45;
static const int MarginTop = 15;
static const int MarginBottom = 30;
static const int GridLines = 5;

static QString axis_label(double value, const QString &unit)
{
	static const struct { double factor; const char *prefix; } prefixes[] = {
		{1e9, "G"}, {1e6, "M"}, {1e3, "k"}, {1, ""}, {1e-3, "m"}, {1e-6, "\u00b5"}};

	const double magnitude = std::abs(value);
	if ((magnitude == 0) || (unit == "dBV"))
		return QString("%1 %2").arg(value, 0, 'g', 4).arg(unit);

	for (const auto &entry : prefixes)
		if (magnitude >= entry.factor)
			return QString("%1 %2%3").arg(value / entry.factor, 0, 'g', 4)
				.arg(QString::fromUtf8(entry.prefix), unit);

	return QString("%1 %2").arg(value, 0, 'g', 4).arg(unit);
}

PlotWidget::PlotWidget(QWidget *parent) :
	QWidget(parent),
	x_min_(0),
	x_max_(1),
	y_min_(0),
	y_max_(1)
{
	setMinimumSize(240, 160);
}

void PlotWidget::set_data(const vector<QPointF> &points, double x_min,
	double x_max, double y_min, double y_max, const QString &x_unit,
	const QString &y_unit)
{
	points_ = points;
	x_min_ = x_min;
	x_max_ = (x_max > x_min) ? x_max : (x_min + 1);
	y_min_ = y_min;
	y_max_ = (y_max > y_min) ? y_max : (y_min + 1);
	x_unit_ = x_unit;
	y_unit_ = y_unit;
	message_.clear();

	update();
}

void PlotWidget::set_message(const QString &message)
{
	points_.clear();
	message_ = message;

	update();
}

const vector<QPointF>& PlotWidget::points() const
{
	return points_;
}

void PlotWidget::paintEvent(QPaintEvent *event)
{
	(void)event;

	QPainter p(this);
	p.fillRect(rect(), QApplication::palette().color(QPalette::Base));

	const QRectF area(MarginLeft, MarginTop,
		width() - MarginLeft - MarginRight, height() - MarginTop - MarginBottom);
	if ((area.width() <= 0) || (area.height() <= 0))
		return;

	const QColor text_color = QApplication::palette().color(QPalette::Text);

	if (!message_.isEmpty()) {
		p.setPen(text_color);
		p.drawText(rect(), Qt::AlignCenter, message_);
		return;
	}

	QColor grid_color = text_color;
	grid_color.setAlpha(60);

	for (int i = 0; i <= GridLines; i++) {
		const double fraction = (double)i / GridLines;
		const double x = area.left() + fraction * area.width();
		const double y = area.bottom() - fraction * area.height();

		p.setPen(grid_color);
		p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
		p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));

		p.setPen(text_color);
		p.drawText(QRectF(x - 50, area.bottom() + 4, 100, MarginBottom - 4),
			Qt::AlignHCenter | Qt::AlignTop,
			axis_label(x_min_ + fraction * (x_max_ - x_min_), x_unit_));
		p.drawText(QRectF(0, y - 10, MarginLeft - 6, 20),
			Qt::AlignRight | Qt::AlignVCenter,
			axis_label(y_min_ + fraction * (y_max_ - y_min_), y_unit_));
	}

	if (points_.empty())
		return;

	QPainterPath path;
	bool first = true;
	for (const QPointF &point : points_) {
		const double x = area.left() +
			(point.x() - x_min_) / (x_max_ - x_min_) * area.width();
		const double y = area.bottom() -
			(std::min(std::max(point.y(), y_min_), y_max_) - y_min_) /
			(y_max_ - y_min_) * area.height();

		if (first)
			path.moveTo(x, y);
		else
			path.lineTo(x, y);
		first = false;
	}

	p.setClipRect(area);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(QPen(QApplication::palette().color(QPalette::Highlight), 1));
	p.drawPath(path);
}

vector<shared_ptr<data::SignalBase>> analog_signals(const Session &session)
{
	vector<shared_ptr<data::SignalBase>> result;

	for (const shared_ptr<data::SignalBase> &base : session.signalbases())
		if ((base->type() == data::SignalBase::AnalogChannel) ||
			(base->type() == data::SignalBase::MathChannel))
			result.push_back(base);

	return result;
}

shared_ptr<data::SignalBase> analog_signal_by_name(const Session &session,
	const QString &internal_name)
{
	for (const shared_ptr<data::SignalBase> &base : analog_signals(session))
		if (base->internal_name() == internal_name)
			return base;

	return nullptr;
}

bool latest_samples(const shared_ptr<data::SignalBase> &signal,
	uint32_t segment_id, uint64_t max_count, vector<float> &samples,
	double &samplerate, uint64_t &total_count)
{
	samples.clear();
	total_count = 0;

	if (!signal || !signal->analog_data())
		return false;

	const auto &segments = signal->analog_data()->analog_segments();
	if (segments.empty())
		return false;

	const shared_ptr<data::AnalogSegment> segment =
		segments[std::min((size_t)segment_id, segments.size() - 1)];

	total_count = segment->get_sample_count();
	samplerate = segment->samplerate();

	const uint64_t first = std::max(segment->first_sample(),
		(total_count > max_count) ? (total_count - max_count) : (uint64_t)0);
	if (total_count <= first)
		return false;

	samples.resize(total_count - first);
	try {
		segment->get_samples(first, total_count, samples.data());
	} catch (data::DiscardedSamples&) {
		samples.clear();
		return false;
	}

	return true;
}

} // namespace analysis
} // namespace views
} // namespace pv
