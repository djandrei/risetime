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

#ifndef RISETIME_PV_SUBWINDOWS_TRIGGER_SUBWINDOW_HPP
#define RISETIME_PV_SUBWINDOWS_TRIGGER_SUBWINDOW_HPP

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>

#include <pv/analysissetup.hpp>
#include <pv/subwindows/subwindowbase.hpp>

class QGroupBox;

namespace pv {
namespace subwindows {
namespace trigger {

class SubWindow : public SubWindowBase
{
	Q_OBJECT

public:
	explicit SubWindow(Session &session, QWidget *parent = nullptr);

	int minimum_width() const override;

	void store_setup();
	void rebuild_scope_trigger();
	void load_setup();

private Q_SLOTS:
	void on_kind_changed(int index);
	void on_device_changed();
	void on_stage_count_changed(int count);
	void on_apply();

private:
	void set_stage_row(int row, const TriggerStageSetup &stage);
	TriggerStageSetup stage_from_row(int row) const;

private:
	QComboBox *kind_;
	QStackedWidget *pages_;
	QSpinBox *stage_count_;
	QTableWidget *stages_;
	QLineEdit *serial_start_, *serial_stop_, *serial_clock_, *serial_value_;
	QSpinBox *serial_channel_, *serial_bits_;
	QSpinBox *pulse_channel_;
	QComboBox *pulse_polarity_;
	QDoubleSpinBox *pulse_min_, *pulse_max_;
	QLineEdit *pulse_linked_;
	QComboBox *protocol_signal_;
	QLineEdit *protocol_text_;
	QSpinBox *protocol_holdoff_;
	QWidget *software_box_;
	QSpinBox *software_before_, *software_after_;
	QGroupBox *scope_box_;
	QLabel *status_;
};

} // namespace trigger
} // namespace subwindows
} // namespace pv

#endif // RISETIME_PV_SUBWINDOWS_TRIGGER_SUBWINDOW_HPP
