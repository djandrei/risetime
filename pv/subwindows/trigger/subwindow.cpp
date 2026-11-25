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

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QPushButton>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/backend/error.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/backend/config.hpp>
#include <pv/widgets/configeditor.hpp>

namespace pv {
namespace subwindows {
namespace trigger {

static const int MaxStages = 16;

enum StageColumn {
	ColumnConditions0,
	ColumnInvert0,
	ColumnLogic,
	ColumnConditions1,
	ColumnInvert1,
	ColumnCount,
	ColumnContiguous,
	ColumnTotal
};

static QComboBox* create_invert_selector(QWidget *parent)
{
	QComboBox *const selector = new QComboBox(parent);
	selector->addItem("==");
	selector->addItem("!=");
	return selector;
}

SubWindow::SubWindow(Session &session, QWidget *parent) :
	SubWindowBase(session, parent)
{
	QVBoxLayout *const layout = new QVBoxLayout(this);

	kind_ = new QComboBox(this);
	kind_->addItem(tr("Simple trigger (set on each channel)"));
	kind_->addItem(tr("Stage trigger"));
	kind_->addItem(tr("Serial trigger"));
	kind_->addItem(tr("Pulse trigger (software)"));
	kind_->addItem(tr("Protocol trigger (software)"));
	layout->addWidget(kind_);

	QLabel *const hint = new QLabel(tr("Conditions give one character per "
		"channel, highest channel first: X don't care, 0 low, 1 high, "
		"R rising, F falling, C either edge. Empty means all X."), this);
	hint->setWordWrap(true);
	layout->addWidget(hint);

	pages_ = new QStackedWidget(this);
	pages_->addWidget(new QWidget(pages_));

	QWidget *const stage_page = new QWidget(pages_);
	QVBoxLayout *const stage_layout = new QVBoxLayout(stage_page);
	QFormLayout *const stage_form = new QFormLayout();
	stage_count_ = new QSpinBox(stage_page);
	stage_count_->setRange(1, MaxStages);
	stage_form->addRow(tr("Stages"), stage_count_);
	stage_layout->addLayout(stage_form);
	stages_ = new QTableWidget(0, ColumnTotal, stage_page);
	stages_->setHorizontalHeaderLabels({tr("Conditions A"), tr("A"),
		tr("Combine"), tr("Conditions B"), tr("B"), tr("Count"),
		tr("Contiguous")});
	stages_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
	stage_layout->addWidget(stages_);
	pages_->addWidget(stage_page);

	QWidget *const serial_page = new QWidget(pages_);
	QFormLayout *const serial_form = new QFormLayout(serial_page);
	serial_start_ = new QLineEdit(serial_page);
	serial_stop_ = new QLineEdit(serial_page);
	serial_clock_ = new QLineEdit(serial_page);
	serial_channel_ = new QSpinBox(serial_page);
	serial_channel_->setRange(0, 15);
	serial_bits_ = new QSpinBox(serial_page);
	serial_bits_->setRange(1, 16);
	serial_value_ = new QLineEdit(serial_page);
	serial_form->addRow(tr("Start flag"), serial_start_);
	serial_form->addRow(tr("Stop flag"), serial_stop_);
	serial_form->addRow(tr("Clock flag"), serial_clock_);
	serial_form->addRow(tr("Data channel"), serial_channel_);
	serial_form->addRow(tr("Data bits"), serial_bits_);
	serial_form->addRow(tr("Data value (X, 0, 1)"), serial_value_);
	pages_->addWidget(serial_page);

	QWidget *const pulse_page = new QWidget(pages_);
	QFormLayout *const pulse_form = new QFormLayout(pulse_page);
	pulse_channel_ = new QSpinBox(pulse_page);
	pulse_channel_->setRange(0, 63);
	pulse_polarity_ = new QComboBox(pulse_page);
	pulse_polarity_->addItem(tr("High pulse"));
	pulse_polarity_->addItem(tr("Low pulse"));
	pulse_min_ = new QDoubleSpinBox(pulse_page);
	pulse_max_ = new QDoubleSpinBox(pulse_page);
	for (QDoubleSpinBox *box : {pulse_min_, pulse_max_}) {
		box->setRange(0, 1e9);
		box->setDecimals(3);
		box->setSuffix(tr(" \u00b5s"));
		box->setSpecialValueText(tr("No limit"));
	}
	pulse_linked_ = new QLineEdit(pulse_page);
	pulse_form->addRow(tr("Channel"), pulse_channel_);
	pulse_form->addRow(tr("Pulse"), pulse_polarity_);
	pulse_form->addRow(tr("Minimum width"), pulse_min_);
	pulse_form->addRow(tr("Maximum width"), pulse_max_);
	pulse_form->addRow(tr("Other channels (X, 0, 1)"), pulse_linked_);
	pages_->addWidget(pulse_page);

	QWidget *const protocol_page = new QWidget(pages_);
	QFormLayout *const protocol_form = new QFormLayout(protocol_page);
	protocol_signal_ = new QComboBox(protocol_page);
	protocol_signal_->setEditable(true);
	protocol_text_ = new QLineEdit(protocol_page);
	protocol_holdoff_ = new QSpinBox(protocol_page);
	protocol_holdoff_->setRange(0, 3600000);
	protocol_holdoff_->setSuffix(tr(" ms"));
	protocol_form->addRow(tr("Decoder"), protocol_signal_);
	protocol_form->addRow(tr("Annotation contains"), protocol_text_);
	protocol_form->addRow(tr("Ignore matches in the first"), protocol_holdoff_);
	pages_->addWidget(protocol_page);

	layout->addWidget(pages_, 1);

	software_box_ = new QWidget(this);
	QFormLayout *const software_form = new QFormLayout(software_box_);
	software_before_ = new QSpinBox(software_box_);
	software_after_ = new QSpinBox(software_box_);
	for (QSpinBox *box : {software_before_, software_after_}) {
		box->setRange(0, 3600000);
		box->setSuffix(tr(" ms"));
	}
	software_form->addRow(tr("Keep before the trigger"), software_before_);
	software_form->addRow(tr("Record after the trigger"), software_after_);
	layout->addWidget(software_box_);

	scope_box_ = new QGroupBox(tr("Oscilloscope trigger (kept in the device)"), this);
	new QFormLayout(scope_box_);
	layout->addWidget(scope_box_);
	connect(&session_, SIGNAL(device_changed()), this, SLOT(on_device_changed()));

	QPushButton *const apply = new QPushButton(tr("Apply"), this);
	layout->addWidget(apply);

	status_ = new QLabel(this);
	status_->setWordWrap(true);
	layout->addWidget(status_);

	connect(kind_, SIGNAL(currentIndexChanged(int)),
		this, SLOT(on_kind_changed(int)));
	connect(stage_count_, SIGNAL(valueChanged(int)),
		this, SLOT(on_stage_count_changed(int)));
	connect(apply, SIGNAL(clicked()), this, SLOT(on_apply()));

	load_setup();
}

int SubWindow::minimum_width() const
{
	return 520;
}

void SubWindow::set_stage_row(int row, const TriggerStageSetup &stage)
{
	QLineEdit *const conditions0 = new QLineEdit(stage.conditions0, stages_);
	QLineEdit *const conditions1 = new QLineEdit(stage.conditions1, stages_);
	QComboBox *const invert0 = create_invert_selector(stages_);
	QComboBox *const invert1 = create_invert_selector(stages_);
	QComboBox *const logic = new QComboBox(stages_);
	QSpinBox *const count = new QSpinBox(stages_);
	QCheckBox *const contiguous = new QCheckBox(stages_);

	logic->addItem(tr("Or"));
	logic->addItem(tr("And"));
	count->setRange(0, 65535);

	invert0->setCurrentIndex(stage.invert0 ? 1 : 0);
	invert1->setCurrentIndex(stage.invert1 ? 1 : 0);
	logic->setCurrentIndex(stage.combine_with_and ? 1 : 0);
	count->setValue(stage.count);
	contiguous->setChecked(stage.contiguous);

	stages_->setCellWidget(row, ColumnConditions0, conditions0);
	stages_->setCellWidget(row, ColumnInvert0, invert0);
	stages_->setCellWidget(row, ColumnLogic, logic);
	stages_->setCellWidget(row, ColumnConditions1, conditions1);
	stages_->setCellWidget(row, ColumnInvert1, invert1);
	stages_->setCellWidget(row, ColumnCount, count);
	stages_->setCellWidget(row, ColumnContiguous, contiguous);
}

TriggerStageSetup SubWindow::stage_from_row(int row) const
{
	const auto line_edit = [&](int column) {
		return qobject_cast<QLineEdit*>(stages_->cellWidget(row, column));
	};
	const auto combo = [&](int column) {
		return qobject_cast<QComboBox*>(stages_->cellWidget(row, column));
	};

	return {
		line_edit(ColumnConditions0)->text(),
		line_edit(ColumnConditions1)->text(),
		combo(ColumnLogic)->currentIndex() == 1,
		combo(ColumnInvert0)->currentIndex() == 1,
		combo(ColumnInvert1)->currentIndex() == 1,
		qobject_cast<QSpinBox*>(stages_->cellWidget(row, ColumnCount))->value(),
		qobject_cast<QCheckBox*>(
			stages_->cellWidget(row, ColumnContiguous))->isChecked()};
}

void SubWindow::load_setup()
{
	const TriggerSetup &setup = session_.trigger_setup();

	const int stage_count = setup.stages.empty() ? 1 : (int)setup.stages.size();
	stages_->setRowCount(stage_count);
	for (int row = 0; row < stage_count; row++)
		set_stage_row(row, setup.stages.empty() ?
			TriggerStageSetup{"", "", false, false, false, 1, false} :
			setup.stages[row]);
	stage_count_->setValue(stage_count);

	serial_start_->setText(setup.serial_start);
	serial_stop_->setText(setup.serial_stop);
	serial_clock_->setText(setup.serial_clock);
	serial_channel_->setValue(setup.serial_data_channel);
	serial_bits_->setValue(setup.serial_data_bits);
	serial_value_->setText(setup.serial_data_value);

	pulse_channel_->setValue(setup.pulse_channel);
	pulse_polarity_->setCurrentIndex(setup.pulse_high ? 0 : 1);
	pulse_min_->setValue(setup.pulse_min_us);
	pulse_max_->setValue(setup.pulse_max_us);
	pulse_linked_->setText(setup.pulse_linked);

	protocol_signal_->clear();
	for (const std::shared_ptr<data::SignalBase> &base : session_.signalbases())
		if (base->is_decode_signal())
			protocol_signal_->addItem(base->name());
	protocol_signal_->setEditText(setup.protocol_signal);
	protocol_text_->setText(setup.protocol_text);
	protocol_holdoff_->setValue(setup.protocol_holdoff_ms);

	software_before_->setValue(setup.software_before_ms);
	software_after_->setValue(setup.software_after_ms);

	kind_->setCurrentIndex(setup.kind);
	pages_->setCurrentIndex(setup.kind);
	software_box_->setVisible(setup.kind >= TriggerSetupPulse);

	rebuild_scope_trigger();
}

void SubWindow::store_setup()
{
	TriggerSetup &setup = session_.trigger_setup();

	setup.kind = kind_->currentIndex();

	setup.stages.clear();
	for (int row = 0; row < stages_->rowCount(); row++)
		setup.stages.push_back(stage_from_row(row));

	setup.serial_start = serial_start_->text();
	setup.serial_stop = serial_stop_->text();
	setup.serial_clock = serial_clock_->text();
	setup.serial_data_channel = serial_channel_->value();
	setup.serial_data_bits = serial_bits_->value();
	setup.serial_data_value = serial_value_->text();

	setup.pulse_channel = pulse_channel_->value();
	setup.pulse_high = (pulse_polarity_->currentIndex() == 0);
	setup.pulse_min_us = pulse_min_->value();
	setup.pulse_max_us = pulse_max_->value();
	setup.pulse_linked = pulse_linked_->text();
	setup.protocol_signal = protocol_signal_->currentText();
	setup.protocol_text = protocol_text_->text();
	setup.protocol_holdoff_ms = protocol_holdoff_->value();
	setup.software_before_ms = software_before_->value();
	setup.software_after_ms = software_after_->value();
}

void SubWindow::on_device_changed()
{
	rebuild_scope_trigger();
}

void SubWindow::rebuild_scope_trigger()
{
	QFormLayout *const form = qobject_cast<QFormLayout*>(scope_box_->layout());
	while (QLayoutItem *const entry = form->takeAt(0)) {
		delete entry->widget();
		delete entry;
	}

	int rows = 0;
	const auto add = [&](const QString &label,
		const std::shared_ptr<backend::ConfigItem> &item) {
		if (!item)
			return;
		form->addRow(label, widgets::create_config_editor(item, scope_box_));
		rows++;
	};

	add(tr("Source"), session_.find_option("trigger_source"));
	add(tr("Slope"), session_.find_option("trigger_slope"));
	add(tr("Position (%)"), session_.find_option("horiz_triggerpos"));
	add(tr("Hold-off"), session_.find_option("trigger_holdoff"));
	add(tr("Noise margin"), session_.find_option("trigger_margin"));

	for (const std::shared_ptr<data::SignalBase> &base : session_.signalbases())
		if ((base->type() == data::SignalBase::AnalogChannel) && base->channel())
			add(tr("Level of %1 (V)").arg(base->name()),
				session_.find_option("trigger_level", base->channel()));

	scope_box_->setVisible(rows > 0);
}

void SubWindow::on_kind_changed(int index)
{
	pages_->setCurrentIndex(index);
	software_box_->setVisible(index >= TriggerSetupPulse);
}

void SubWindow::on_stage_count_changed(int count)
{
	const int previous = stages_->rowCount();
	stages_->setRowCount(count);

	for (int row = previous; row < count; row++)
		set_stage_row(row, {"", "", false, false, false, 1, false});
}

void SubWindow::on_apply()
{
	store_setup();

	try {
		session_.apply_trigger_setup();
		status_->setText(tr("Trigger set."));
	} catch (const backend::Error &e) {
		status_->setText(tr("The trigger was not set: %1").arg(e.what()));
	}
}

} // namespace trigger
} // namespace subwindows
} // namespace pv
