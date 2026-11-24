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

#ifndef RISETIME_PV_VIEWS_SPECTRUM_VIEW_HPP
#define RISETIME_PV_VIEWS_SPECTRUM_VIEW_HPP

#include <QCheckBox>
#include <QComboBox>
#include <QSpinBox>
#include <QTimer>

#include <pv/views/viewbase.hpp>
#include <pv/views/analysis/plotwidget.hpp>

namespace pv {
namespace views {
namespace spectrum {

class View : public ViewBase
{
	Q_OBJECT

public:
	explicit View(Session &session, bool is_main_view = false,
		QMainWindow *parent = nullptr);

	ViewType get_type() const override;

	void save_settings(QSettings &settings) const override;
	void restore_settings(QSettings &settings) override;

	void set_source(const QString &internal_name);
	void update_plot();

	const analysis::PlotWidget* plot() const;

public Q_SLOTS:
	void signals_changed() override;

private Q_SLOTS:
	void on_settings_changed();
	void refresh();

private:
	void populate_sources();
	QString state_key() const;

private:
	QComboBox *source_selector_;
	QComboBox *length_selector_;
	QComboBox *window_selector_;
	QCheckBox *ignore_dc_cb_;
	QComboBox *y_mode_selector_;
	QSpinBox *db_range_sb_;
	analysis::PlotWidget *plot_;

	QString source_;
	QTimer refresh_timer_;
	QString last_state_key_;
};

} // namespace spectrum
} // namespace views
} // namespace pv

#endif // RISETIME_PV_VIEWS_SPECTRUM_VIEW_HPP
