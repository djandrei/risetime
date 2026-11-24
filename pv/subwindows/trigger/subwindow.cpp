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
#include <QHeaderView>
#include <QPushButton>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/backend/error.hpp>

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

	layout->addWidget(pages_, 1);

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

	kind_->setCurrentIndex(setup.kind);
	pages_->setCurrentIndex(setup.kind);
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
}

void SubWindow::on_kind_changed(int index)
{
	pages_->setCurrentIndex(index);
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
