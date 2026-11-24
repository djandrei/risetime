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

#ifndef RISETIME_PV_SUBWINDOWS_SEARCH_SUBWINDOW_HPP
#define RISETIME_PV_SUBWINDOWS_SEARCH_SUBWINDOW_HPP

#include <map>
#include <memory>

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QString>

#include <pv/subwindows/subwindowbase.hpp>

namespace pv {

namespace views {
namespace trace {
class View;
}
}

namespace subwindows {
namespace search {

class SubWindow : public SubWindowBase
{
	Q_OBJECT

public:
	explicit SubWindow(Session &session, QWidget *parent = nullptr);

	int minimum_width() const override;

	bool search(bool forward, uint64_t from, uint64_t &match) const;

public Q_SLOTS:
	void on_signals_changed() override;

private Q_SLOTS:
	void on_next();
	void on_previous();
	void on_condition_changed();
	void on_start_changed();
	void rebuild();

private:
	std::shared_ptr<views::trace::View> trace_view() const;
	void run_search(bool forward);
	void populate_start_selector();

private:
	QFormLayout *channel_layout_;
	std::map<QString, QComboBox*> condition_selectors_;
	QComboBox *start_selector_;
	QLabel *status_;

	bool has_last_match_;
	uint64_t last_match_;
	bool updating_;
};

} // namespace search
} // namespace subwindows
} // namespace pv

#endif // RISETIME_PV_SUBWINDOWS_SEARCH_SUBWINDOW_HPP
