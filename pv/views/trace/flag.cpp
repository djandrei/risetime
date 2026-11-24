/*
 * This file is part of the PulseView project.
 *
 * Copyright (C) 2014 Joel Holdsworth <joel@airwebreathe.org.uk>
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

#include "timemarker.hpp"
#include "view.hpp"
#include "ruler.hpp"

#include <QColor>
#include <QFormLayout>
#include <QLineEdit>
#include <QMenu>
#include <QApplication>

#include <glibmm.h>

#include <pv/session.hpp>
#include <pv/widgets/colorbutton.hpp>
#include <pv/widgets/popup.hpp>

#include "tracepalette.hpp"

using std::enable_shared_from_this;
using std::shared_ptr;

namespace pv {
namespace views {
namespace trace {

const QColor Flag::FillColor(0x73, 0xD2, 0x16);

Flag::Flag(View &view, const pv::util::Timestamp& time, const QString &text) :
	TimeMarker(view, flag_color_, time),
	text_(text),
	flag_color_(FillColor)
{
}

Flag::Flag(const Flag &flag) :
	TimeMarker(flag.view_, flag_color_, flag.time_),
	enable_shared_from_this<Flag>(flag),
	text_(flag.text_),
	flag_color_(flag.flag_color_),
	note_(flag.note_)
{
}

QColor Flag::color() const
{
	return flag_color_;
}

void Flag::set_color(const QColor &color)
{
	flag_color_ = color;
	view_.time_item_appearance_changed(true, true);
}

QString Flag::note() const
{
	return note_;
}

void Flag::set_note(const QString &note)
{
	note_ = note;
}

bool Flag::enabled() const
{
	return true;
}

/**
 * Returns the text used to display this flag item. This is not necessarily the
 * name that the user has given it.
 */
QString Flag::get_display_text() const
{
	QString s;

	const shared_ptr<TimeItem> ref_item = view_.ruler()->get_reference_item();

	if (!ref_item || (ref_item.get() == this))
		s = text_;
	else
		s = Ruler::format_time_with_distance(
			ref_item->time(), ref_item->delta(time_),
			view_.tick_prefix(), view_.time_unit(), view_.tick_precision());

	return s;
}

/**
 * Returns the text of this flag item, i.e. the user-editable name.
 */
QString Flag::get_text() const
{
	return text_;
}

void Flag::set_text(const QString &text)
{
	text_ = text;
	view_.time_item_appearance_changed(true, false);
}

QRectF Flag::label_rect(const QRectF &rect) const
{
	QRectF r;

	const shared_ptr<TimeItem> ref_item = view_.ruler()->get_reference_item();

	if (!ref_item || (ref_item.get() == this)) {
		r = TimeMarker::label_rect(rect);
	} else {
		// TODO: Remove code duplication between here and cursor.cpp
		const float x = get_x();

		QFontMetrics m(QApplication::font());
		QSize text_size = m.boundingRect(get_display_text()).size();

		const QSizeF label_size(
			text_size.width() + LabelPadding.width() * 2,
			text_size.height() + LabelPadding.height() * 2);

		const float height = label_size.height();
		const float top =
			rect.height() - label_size.height() - TimeMarker::ArrowSize - 0.5f;

		const pv::util::Timestamp& delta = ref_item->delta(time_);

		if (delta >= 0)
			r = QRectF(x, top, label_size.width(), height);
		else
			r = QRectF(x - label_size.width(), top, label_size.width(), height);
	}

	return r;
}

pv::widgets::Popup* Flag::create_popup(QWidget *parent)
{
	using pv::widgets::Popup;

	Popup *const popup = TimeMarker::create_popup(parent);
	popup->set_position(parent->mapToGlobal(
		drag_point(parent->rect())), Popup::Bottom);

	QFormLayout *const form = (QFormLayout*)popup->layout();

	QLineEdit *const text_edit = new QLineEdit(popup);
	text_edit->setText(text_);

	connect(text_edit, SIGNAL(textChanged(const QString&)),
		this, SLOT(on_text_changed(const QString&)));

	form->insertRow(0, tr("Text"), text_edit);

	pv::widgets::ColorButton *const color_button = new pv::widgets::ColorButton(
		TracePalette::Rows, TracePalette::Cols, popup);
	color_button->set_palette(TracePalette::Colors);
	color_button->set_color(flag_color_);
	connect(color_button, SIGNAL(selected(const QColor&)),
		this, SLOT(on_color_changed(const QColor&)));
	form->addRow(tr("Color"), color_button);

	QLineEdit *const note_edit = new QLineEdit(popup);
	note_edit->setText(note_);
	connect(note_edit, SIGNAL(textChanged(const QString&)),
		this, SLOT(on_note_changed(const QString&)));
	form->addRow(tr("Note"), note_edit);

	return popup;
}

QMenu* Flag::create_header_context_menu(QWidget *parent)
{
	QMenu *const menu = new QMenu(parent);

	QAction *const del = new QAction(tr("Delete"), this);
	del->setShortcuts(QKeySequence::Delete);
	connect(del, SIGNAL(triggered()), this, SLOT(on_delete()));
	menu->addAction(del);

	QAction *const snap_disable = new QAction(tr("Disable snapping"), this);
	snap_disable->setCheckable(true);
	snap_disable->setChecked(snapping_disabled_);
	connect(snap_disable, &QAction::toggled, this, [=](bool checked){snapping_disabled_ = checked;});
	menu->addAction(snap_disable);

	menu->addSeparator();

	QAction *const delete_before =
		new QAction(tr("Delete data before this marker"), this);
	connect(delete_before, SIGNAL(triggered()),
		this, SLOT(on_delete_data_before()));
	menu->addAction(delete_before);

	QAction *const delete_after =
		new QAction(tr("Delete data after this marker"), this);
	connect(delete_after, SIGNAL(triggered()),
		this, SLOT(on_delete_data_after()));
	menu->addAction(delete_after);

	return menu;
}

void Flag::delete_pressed()
{
	on_delete();
}

void Flag::on_delete()
{
	view_.remove_flag(shared_ptr<Flag>(shared_from_this()));
}

void Flag::on_text_changed(const QString &text)
{
	set_text(text);
}

void Flag::on_color_changed(const QColor &color)
{
	set_color(color);
}

void Flag::on_note_changed(const QString &note)
{
	set_note(note);
}

void Flag::on_delete_data_before()
{
	view_.delete_data(Session::DeleteBefore, time_, time_);
}

void Flag::on_delete_data_after()
{
	view_.delete_data(Session::DeleteAfter, time_, time_);
}

} // namespace trace
} // namespace views
} // namespace pv
