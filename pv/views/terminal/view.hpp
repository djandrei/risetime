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

#include <cstdint>
#include <vector>

#include <QComboBox>
#include <QElapsedTimer>
#include <QPlainTextEdit>
#include <QTextCharFormat>
#include <QTimer>

#include <pv/data/terminaltext.hpp>
#include <pv/views/viewbase.hpp>

class QAction;
class QCheckBox;
class QLabel;
class QLineEdit;

namespace pv {
namespace views {
namespace terminal {

/**
 * Shows the bytes that decoders output, such as a UART console or boot log,
 * as text. New data is appended while a capture runs.
 */
class View : public ViewBase
{
	Q_OBJECT

public:
	/// A decoder output the view can show.
	struct Source;

	explicit View(Session &session, bool is_main_view = false,
		QMainWindow *parent = nullptr);

	ViewType get_type() const override;

	void add_decode_signal(shared_ptr<data::DecodeSignal> signal) override;
	void remove_decode_signal(shared_ptr<data::DecodeSignal> signal) override;
	void clear_decode_signals() override;

	/// Selects the first output of a decoder signal; false if it has none.
	bool select_decoder(const data::DecodeSignal *signal);
	void set_follow(bool follow);
	bool follow() const;

	/// Rebuilds the text from the selected source(s).
	void update_text();
	QString text() const;

	/// Sample of the first byte of a line; false if the line has none.
	bool line_sample(int line, uint64_t &sample) const;
	/// Moves the trace view to the start of a line and puts the cursors there.
	bool jump_to_line(int line);

private Q_SLOTS:
	void on_source_changed();
	void on_settings_changed();
	void refresh();
	void on_find_next();
	void on_find_previous();
	void on_copy_all();
	void on_save();
	void on_scrolled(int value);
	void on_selection_changed();

protected:
	bool eventFilter(QObject *object, QEvent *event) override;

private:
	void populate_sources();
	std::vector<Source> selected_sources() const;
	uint64_t chunk_count() const;
	void reset_text();
	/// Converts the collected bytes from rendered_ on and appends the text.
	void render_new(bool final);
	void append_piece(const QString &piece, const data::TextStyle &style,
		size_t byte_index);
	void flush_pending();
	QTextCharFormat format_for(const data::TextStyle &style) const;
	double samplerate() const;
	void scroll_to_end();

private:
	QComboBox *source_selector_;
	QComboBox *encoding_;
	QComboBox *escapes_;
	QCheckBox *timestamps_;
	QCheckBox *follow_;
	QCheckBox *wrap_;
	QLineEdit *find_;
	QLabel *selection_;
	QPlainTextEdit *text_;
	QTimer refresh_timer_;
	QElapsedTimer last_rebuild_;

	uint64_t last_chunk_count_;
	bool single_source_;
	std::vector<uint8_t> bytes_;
	std::vector<uint64_t> samples_;
	size_t rendered_;
	data::TextState state_;
	std::vector<uint64_t> line_samples_;
	bool at_line_start_;
	int line_text_start_; ///< Where the text of the last line starts.
	int overwrite_at_;    ///< Where a CR left the cursor; -1: at the end.
	QString pending_;
	data::TextStyle pending_style_;
	bool appending_;
};

} // namespace terminal
} // namespace views
} // namespace pv

#endif // RISETIME_PV_VIEWS_TERMINAL_VIEW_HPP
