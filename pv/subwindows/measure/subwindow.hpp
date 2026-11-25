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

#ifndef RISETIME_PV_SUBWINDOWS_MEASURE_SUBWINDOW_HPP
#define RISETIME_PV_SUBWINDOWS_MEASURE_SUBWINDOW_HPP

#include <memory>

#include <future>
#include <map>
#include <vector>

#include <QComboBox>
#include <QString>
#include <QTableWidget>
#include <QTimer>

#include <pv/data/signalbase.hpp>
#include <pv/analysissetup.hpp>
#include <pv/subwindows/subwindowbase.hpp>

class QPlainTextEdit;

namespace pv {

namespace data {
class LogicSegment;
class SignalBase;
}

namespace views {
namespace trace {
class View;
}
}

namespace subwindows {
namespace measure {

class SubWindow : public SubWindowBase
{
	Q_OBJECT

public:
	explicit SubWindow(Session &session, QWidget *parent = nullptr);

	int minimum_width() const override;

	QString marker_distance_text(const MarkerDistanceSetup &setup) const;
	QString edge_statistics_text(const EdgeStatisticsSetup &setup) const;
	QString edge_distance_text(const EdgeDistanceSetup &setup) const;
	QString analog_measurement_text(const QString &channel,
		bool use_range = false, uint64_t range_start = 0,
		uint64_t range_end = 0) const;
	QString range_measurement_text(const QString &channel, uint64_t range_start,
		uint64_t range_end) const;

#ifdef ENABLE_DECODE
	bool extension_samples(const QString &channel, std::vector<float> &analog,
		std::vector<uint8_t> &digital, double &samplerate,
		double *range_start = nullptr) const;
	QString run_extension_measurement(const QString &extension_id,
		const QString &channel) const;
#endif

public Q_SLOTS:
	void on_signals_changed() override;

private Q_SLOTS:
	void refresh();
	void on_add_marker_distance();
	void on_remove_marker_distance();
	void on_add_edge_statistics();
	void on_remove_edge_statistics();
	void on_add_edge_distance();
	void on_remove_edge_distance();
	void on_add_analog_channel();
	void on_remove_analog_channel();
	void on_notes_changed();
	void on_add_extension_measurement();
	void on_remove_extension_measurement();
	void rebuild_tables();

private:
	std::shared_ptr<views::trace::View> trace_view() const;
	bool marker_sample(const QString &marker, uint64_t &sample) const;
	std::shared_ptr<data::LogicSegment> logic_segment(const QString &channel,
		int &index) const;
	QString channel_label(const QString &channel) const;
	QString state_key() const;
	void populate_selectors();

private:
	QComboBox *distance_first_, *distance_second_;
	QTableWidget *distance_table_;

	QComboBox *statistics_channel_, *statistics_first_, *statistics_second_;
	QTableWidget *statistics_table_;

	QComboBox *edge_first_channel_, *edge_first_type_;
	QComboBox *edge_second_channel_, *edge_second_type_, *edge_start_;
	QTableWidget *edge_table_;

	QComboBox *analog_channel_;
	QTableWidget *analog_table_;
	QTableWidget *range_table_;
	QPlainTextEdit *notes_;

	QComboBox *extension_selector_, *extension_channel_;
	QTableWidget *extension_table_;

	struct ExtensionRow
	{
		QString state;
		QString text;
		QString pending_state;
		QString channel;
		double range_start = 0;
		std::future<std::pair<QString, std::vector<data::SignalBase::RuleLine>>> pending;
	};
	std::map<QString, ExtensionRow> extension_rows_;

	QTimer refresh_timer_;
	QString last_state_key_;
	QString last_selector_key_;
};

} // namespace measure
} // namespace subwindows
} // namespace pv

#endif // RISETIME_PV_SUBWINDOWS_MEASURE_SUBWINDOW_HPP
