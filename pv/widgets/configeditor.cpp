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

#include "configeditor.hpp"

#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QDoubleSpinBox>
#include <QLabel>

#include <pv/backend/config.hpp>
#include <pv/backend/error.hpp>

using std::shared_ptr;
using std::vector;

using pv::backend::ConfigItem;
using pv::backend::Error;

namespace pv {
namespace widgets {

static bool apply_value(const shared_ptr<ConfigItem> &item,
	const Glib::VariantBase &value)
{
	try {
		item->set(value);
		return true;
	} catch (const Error &e) {
		qWarning() << "Setting" << QString::fromStdString(item->identifier())
			<< "failed:" << e.what();
		return false;
	}
}

QWidget* create_config_editor(const shared_ptr<ConfigItem> &item,
	QWidget *parent)
{
	const QString name = QString::fromStdString(item->identifier());

	Glib::VariantBase current;
	try {
		current = item->get();
	} catch (const Error &e) {
		QLabel *const label = new QLabel(e.what(), parent);
		label->setObjectName(name);
		return label;
	}

	const auto named = item->named_values();
	if (!named.empty()) {
		QComboBox *const combo = new QComboBox(parent);
		combo->setObjectName(name);
		combo->setEnabled(item->can_set());

		vector<Glib::VariantBase> values;
		for (const auto &entry : named) {
			combo->addItem(QString::fromStdString(entry.second));
			values.push_back(entry.first);
			if (g_variant_equal(entry.first.gobj(), current.gobj()))
				combo->setCurrentIndex(combo->count() - 1);
		}

		QObject::connect(combo, QOverload<int>::of(&QComboBox::activated), combo,
			[item, values](int index) {
				if ((index >= 0) && (index < (int)values.size()))
					apply_value(item, values[index]);
			});
		return combo;
	}

	if (current.is_of_type(Glib::VariantType("b"))) {
		QCheckBox *const box = new QCheckBox(parent);
		box->setObjectName(name);
		box->setEnabled(item->can_set());
		box->setChecked(Glib::VariantBase::cast_dynamic<
			Glib::Variant<bool>>(current).get());
		QObject::connect(box, &QCheckBox::toggled, box, [item](bool checked) {
			apply_value(item, Glib::Variant<bool>::create(checked));
		});
		return box;
	}

	double number = 0;
	if (backend::numeric_value(current, number)) {
		QDoubleSpinBox *const spin = new QDoubleSpinBox(parent);
		spin->setObjectName(name);
		spin->setEnabled(item->can_set());
		spin->setRange(-1e12, 1e12);
		spin->setDecimals(current.is_of_type(Glib::VariantType("d")) ? 3 : 0);
		spin->setValue(number);
		QObject::connect(spin,
			QOverload<double>::of(&QDoubleSpinBox::valueChanged), spin,
			[item, current, spin](double value) {
				if (apply_value(item, backend::numeric_variant_like(current, value)))
					return;
				double restored = 0;
				try {
					if (backend::numeric_value(item->get(), restored)) {
						spin->blockSignals(true);
						spin->setValue(restored);
						spin->blockSignals(false);
					}
				} catch (const Error&) {
				}
			});
		return spin;
	}

	gchar *const text = g_variant_print(const_cast<GVariant*>(current.gobj()), FALSE);
	QLabel *const label = new QLabel(QString::fromUtf8(text), parent);
	g_free(text);
	label->setObjectName(name);
	return label;
}

} // namespace widgets
} // namespace pv
