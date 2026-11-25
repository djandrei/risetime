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

#ifndef RISETIME_PV_VIEWS_TERMINAL_VIEW_HPP
#define RISETIME_PV_VIEWS_TERMINAL_VIEW_HPP

#include <QComboBox>
#include <QPlainTextEdit>
#include <QTimer>

#include <pv/views/viewbase.hpp>

namespace pv {
namespace views {
namespace terminal {

class View : public ViewBase
{
	Q_OBJECT

public:
	explicit View(Session &session, bool is_main_view = false,
		QMainWindow *parent = nullptr);

	ViewType get_type() const override;

	void add_decode_signal(shared_ptr<data::DecodeSignal> signal) override;
	void remove_decode_signal(shared_ptr<data::DecodeSignal> signal) override;
	void clear_decode_signals() override;

	void update_text();
	QString text() const;

private Q_SLOTS:
	void on_source_changed();
	void refresh();

private:
	void populate_sources();
	uint64_t chunk_count() const;

private:
	QComboBox *source_selector_;
	QPlainTextEdit *text_;
	QTimer refresh_timer_;
	uint64_t last_chunk_count_;
};

} // namespace terminal
} // namespace views
} // namespace pv

#endif // RISETIME_PV_VIEWS_TERMINAL_VIEW_HPP
