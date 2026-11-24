/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2013 Joel Holdsworth <joel@airwebreathe.org.uk>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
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

#include <algorithm>
#include <cassert>
#include <string>
#include <utility>

#include <pv/backend/backend.hpp>

#include "exportmenu.hpp"

using std::find_if;
using std::map;
using std::pair;
using std::string;
using std::shared_ptr;
using std::vector;

using pv::backend::FileFormat;

namespace pv {
namespace widgets {

ExportMenu::ExportMenu(QWidget *parent,
	vector< shared_ptr<FileFormat> > formats,
	vector<QAction *>open_actions) :
	QMenu(parent),
	formats_(formats),
	mapper_(this)
{
	if (!open_actions.empty()) {
		bool first_action = true;
		for (auto open_action : open_actions) {
			addAction(open_action);

			if (first_action) {
				first_action = false;
				setDefaultAction(open_action);
			}
		}
		addSeparator();
	}

	for (const shared_ptr<FileFormat> &f : formats_) {
		if (f->name() == "srzip")
			continue;

		assert(f);
		QAction *const action =	addAction(tr("Export %1...")
			.arg(QString::fromStdString(f->description())));
		action->setData(QVariant::fromValue((void*)f.get()));
		mapper_.setMapping(action, action);
		connect(action, SIGNAL(triggered()), &mapper_, SLOT(map()));
	}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	connect(&mapper_, SIGNAL(mappedObject(QObject*)),
		this, SLOT(on_action(QObject*)));
#else
	connect(&mapper_, SIGNAL(mapped(QObject*)),
		this, SLOT(on_action(QObject*)));
#endif
}

void ExportMenu::on_action(QObject *action)
{
	assert(action);

	const auto iter = find_if(formats_.cbegin(), formats_.cend(),
		[&](const shared_ptr<FileFormat> &f) {
			return f.get() ==
				((QAction*)action)->data().value<void*>(); });
	if (iter == formats_.cend())
		return;

	format_selected(*iter);
}

}  // namespace widgets
}  // namespace pv
