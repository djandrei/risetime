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

#ifndef RISETIME_PV_DIALOGS_CALIBRATION_HPP
#define RISETIME_PV_DIALOGS_CALIBRATION_HPP

#include <memory>

#include <QDialog>
#include <QLabel>

namespace pv {

namespace backend {
class Device;
}

namespace dialogs {

class Calibration : public QDialog
{
	Q_OBJECT

public:
	Calibration(std::shared_ptr<backend::Device> device, QWidget *parent = nullptr);

	bool run(const QString &action_id);

	QString status() const;

private:
	std::shared_ptr<backend::Device> device_;
	QLabel *status_;
};

} // namespace dialogs
} // namespace pv

#endif // RISETIME_PV_DIALOGS_CALIBRATION_HPP
