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

#include "calibration.hpp"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <pv/backend/channel.hpp>
#include <pv/backend/config.hpp>
#include <pv/backend/device.hpp>
#include <pv/backend/error.hpp>
#include <pv/widgets/configeditor.hpp>

using std::shared_ptr;

namespace pv {
namespace dialogs {

Calibration::Calibration(shared_ptr<backend::Device> device, QWidget *parent) :
	QDialog(parent),
	device_(device),
	status_(new QLabel(this))
{
	setWindowTitle(tr("Calibration"));
	setMinimumWidth(480);

	QVBoxLayout *const layout = new QVBoxLayout(this);

	QLabel *const hint = new QLabel(tr("Disconnect all probes before an "
		"automatic calibration. After starting it, run a capture; the device "
		"calibrates while the capture runs. Save the result in the device when "
		"it is done."), this);
	hint->setWordWrap(true);
	layout->addWidget(hint);

	for (const backend::DeviceAction &action : device_->actions()) {
		QPushButton *const button =
			new QPushButton(tr(action.name.c_str()), this);
		const QString id = QString::fromStdString(action.id);
		button->setObjectName(id);
		connect(button, &QPushButton::clicked, this, [this, id]() { run(id); });
		layout->addWidget(button);
	}

	for (const shared_ptr<backend::ChannelGroup> &group : device_->channel_groups()) {
		QGroupBox *box = nullptr;
		QFormLayout *form = nullptr;

		for (const shared_ptr<backend::ConfigItem> &item : group->config_items()) {
			if ((item->identifier() != "calibration_gain") &&
				(item->identifier() != "calibration_offset"))
				continue;

			if (!box) {
				box = new QGroupBox(QString::fromStdString(group->name()), this);
				form = new QFormLayout(box);
				layout->addWidget(box);
			}

			form->addRow((item->identifier() == "calibration_gain") ?
				tr("Gain") : tr("Offset"),
				widgets::create_config_editor(item, box));
		}
	}

	status_->setWordWrap(true);
	layout->addWidget(status_);

	QDialogButtonBox *const buttons =
		new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(buttons, SIGNAL(rejected()), this, SLOT(reject()));
	layout->addWidget(buttons);
}

bool Calibration::run(const QString &action_id)
{
	try {
		device_->run_action(action_id.toStdString());
	} catch (const backend::Error &e) {
		status_->setText(tr("Failed: %1").arg(e.what()));
		return false;
	}

	status_->setText((action_id == "calibration_auto") ?
		tr("Automatic calibration is armed. Run a capture now.") :
		tr("Done."));
	return true;
}

QString Calibration::status() const
{
	return status_->text();
}

} // namespace dialogs
} // namespace pv
