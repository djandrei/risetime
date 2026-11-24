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

#ifndef RISETIME_PV_VIEWS_ANALYSIS_PLOTWIDGET_HPP
#define RISETIME_PV_VIEWS_ANALYSIS_PLOTWIDGET_HPP

#include <memory>
#include <vector>

#include <QPointF>
#include <QString>
#include <QWidget>

namespace pv {

class Session;

namespace data {
class SignalBase;
}

namespace views {
namespace analysis {

class PlotWidget : public QWidget
{
	Q_OBJECT

public:
	explicit PlotWidget(QWidget *parent = nullptr);

	void set_data(const std::vector<QPointF> &points, double x_min,
		double x_max, double y_min, double y_max, const QString &x_unit,
		const QString &y_unit);

	void set_message(const QString &message);

	const std::vector<QPointF>& points() const;

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	std::vector<QPointF> points_;
	double x_min_, x_max_, y_min_, y_max_;
	QString x_unit_, y_unit_;
	QString message_;
};

std::vector<std::shared_ptr<data::SignalBase>> analog_signals(
	const Session &session);

std::shared_ptr<data::SignalBase> analog_signal_by_name(const Session &session,
	const QString &internal_name);

bool latest_samples(const std::shared_ptr<data::SignalBase> &signal,
	uint32_t segment_id, uint64_t max_count, std::vector<float> &samples,
	double &samplerate, uint64_t &total_count);

} // namespace analysis
} // namespace views
} // namespace pv

#endif // RISETIME_PV_VIEWS_ANALYSIS_PLOTWIDGET_HPP
