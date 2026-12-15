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

#include "view.hpp"

#include <algorithm>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QScrollBar>
#include <QShortcut>
#include <QTextBlock>
#include <QTextCursor>
#include <QToolBar>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/util.hpp>
#include <pv/data/decodesignal.hpp>
#include <pv/data/decode/decoder.hpp>
#include <pv/views/trace/view.hpp>

using std::dynamic_pointer_cast;
using std::shared_ptr;
using std::vector;

using pv::data::DecodeSignal;
using pv::data::EscapeMode;
using pv::data::TextEncoding;
using pv::data::TextStyle;
using pv::data::decode::Decoder;

namespace pv {
namespace views {
namespace terminal {

static const int RefreshInterval = 300;
static const int RebuildInterval = 500;
static const int AllSources = -1;
static const size_t HexLineBytes = 16;

struct View::Source
{
	const DecodeSignal *signal;
	const Decoder *decoder;
	uint32_t class_id;
	QString label;
};

static vector<View::Source> list_sources(
	const vector< shared_ptr<DecodeSignal> > &signals);

/// The 16 basic terminal colours, readable on light and dark backgrounds.
static const QColor Colours[16] = {
	QColor(0x2e, 0x34, 0x36), QColor(0xcc, 0x00, 0x00), QColor(0x4e, 0x9a, 0x06),
	QColor(0xc4, 0xa0, 0x00), QColor(0x34, 0x65, 0xa4), QColor(0x75, 0x50, 0x7b),
	QColor(0x06, 0x98, 0x9a), QColor(0xd3, 0xd7, 0xcf), QColor(0x55, 0x57, 0x53),
	QColor(0xef, 0x29, 0x29), QColor(0x8a, 0xe2, 0x34), QColor(0xfc, 0xe9, 0x4f),
	QColor(0x72, 0x9f, 0xcf), QColor(0xad, 0x7f, 0xa8), QColor(0x34, 0xe2, 0xe2),
	QColor(0xee, 0xee, 0xec)};

static vector<View::Source> list_sources(
	const vector< shared_ptr<DecodeSignal> > &signals)
{
	vector<View::Source> sources;

	for (const shared_ptr<DecodeSignal> &signal : signals)
		for (const shared_ptr<Decoder> &decoder : signal->decoder_stack())
			for (uint32_t i = 0; i < decoder->get_binary_class_count(); i++)
				sources.push_back({signal.get(), decoder.get(), i,
					QString("%1: %2").arg(signal->name(),
						decoder->get_binary_class(i)->description)});

	return sources;
}

View::View(Session &session, bool is_main_view, QMainWindow *parent) :
	ViewBase(session, is_main_view, parent),
	source_selector_(new QComboBox(this)),
	encoding_(new QComboBox(this)),
	escapes_(new QComboBox(this)),
	timestamps_(new QCheckBox(tr("Timestamps"), this)),
	follow_(new QCheckBox(tr("Follow"), this)),
	wrap_(new QCheckBox(tr("Wrap"), this)),
	find_(new QLineEdit(this)),
	selection_(new QLabel(this)),
	text_(new QPlainTextEdit(this)),
	last_chunk_count_(0),
	single_source_(false),
	rendered_(0),
	at_line_start_(true),
	line_text_start_(0),
	overwrite_at_(-1),
	appending_(false)
{
	source_selector_->setObjectName("source");
	encoding_->setObjectName("encoding");
	escapes_->setObjectName("escapes");
	timestamps_->setObjectName("timestamps");
	follow_->setObjectName("follow");
	wrap_->setObjectName("wrap");
	find_->setObjectName("find");
	text_->setObjectName("text");

	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(text_);

	text_->setReadOnly(true);
	text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	text_->setLineWrapMode(QPlainTextEdit::NoWrap);
	text_->setUndoRedoEnabled(false);
	text_->installEventFilter(this);
	text_->viewport()->installEventFilter(this);

	encoding_->addItem(tr("ASCII"), (int)TextEncoding::Ascii);
	encoding_->addItem(tr("UTF-8"), (int)TextEncoding::Utf8);
	encoding_->addItem(tr("Latin-1"), (int)TextEncoding::Latin1);
	encoding_->addItem(tr("Hex"), (int)TextEncoding::Hex);
	escapes_->addItem(tr("Show colours"), (int)EscapeMode::Colour);
	escapes_->addItem(tr("Strip escapes"), (int)EscapeMode::Strip);
	escapes_->addItem(tr("Show escapes"), (int)EscapeMode::Keep);
	escapes_->setToolTip(tr("Terminal escape sequences, such as the colours "
		"of a Linux or U-Boot console"));
	follow_->setChecked(true);
	follow_->setToolTip(tr("Keep the newest line in view; scrolling up turns "
		"it off, the End key turns it on"));
	find_->setPlaceholderText(tr("Find (Ctrl+F)"));
	find_->setClearButtonEnabled(true);
	find_->setMaximumWidth(200);

	if (parent) {
		QToolBar *const toolbar = new QToolBar();
		toolbar->setContextMenuPolicy(Qt::PreventContextMenu);
		parent->addToolBar(toolbar);
		toolbar->addWidget(new QLabel(tr("Source:")));
		toolbar->addWidget(source_selector_);
		toolbar->addWidget(encoding_);
		toolbar->addWidget(escapes_);
		toolbar->addWidget(timestamps_);
		toolbar->addWidget(follow_);
		toolbar->addWidget(wrap_);
		toolbar->addSeparator();
		toolbar->addWidget(find_);
		toolbar->addAction(tr("Previous"), this, SLOT(on_find_previous()));
		toolbar->addAction(tr("Next"), this, SLOT(on_find_next()));
		toolbar->addSeparator();
		toolbar->addAction(tr("Copy all"), this, SLOT(on_copy_all()));
		toolbar->addAction(tr("Save as text..."), this, SLOT(on_save()));
		toolbar->addWidget(selection_);
	} else {
		for (QWidget *const widget : {(QWidget*)source_selector_,
			(QWidget*)encoding_, (QWidget*)escapes_, (QWidget*)timestamps_,
			(QWidget*)follow_, (QWidget*)wrap_, (QWidget*)find_,
			(QWidget*)selection_})
			widget->hide();
	}

	connect(source_selector_, SIGNAL(activated(int)),
		this, SLOT(on_source_changed()));
	connect(encoding_, SIGNAL(currentIndexChanged(int)),
		this, SLOT(on_settings_changed()));
	connect(escapes_, SIGNAL(currentIndexChanged(int)),
		this, SLOT(on_settings_changed()));
	connect(timestamps_, SIGNAL(toggled(bool)), this, SLOT(on_settings_changed()));
	connect(wrap_, &QCheckBox::toggled, this, [this](bool wrap) {
		text_->setLineWrapMode(wrap ?
			QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
	});
	connect(follow_, &QCheckBox::toggled, this, [this](bool follow) {
		if (follow)
			scroll_to_end();
	});
	connect(find_, SIGNAL(returnPressed()), this, SLOT(on_find_next()));
	connect(text_->verticalScrollBar(), SIGNAL(valueChanged(int)),
		this, SLOT(on_scrolled(int)));
	connect(text_->verticalScrollBar(), &QScrollBar::rangeChanged, this,
		[this](int, int) {
			if (follow_->isChecked())
				scroll_to_end();
		});
	connect(text_, SIGNAL(selectionChanged()), this, SLOT(on_selection_changed()));

	QShortcut *const find_shortcut = new QShortcut(QKeySequence::Find, this);
	find_shortcut->setContext(Qt::WidgetWithChildrenShortcut);
	connect(find_shortcut, &QShortcut::activated, this, [this]() {
		find_->setFocus();
		find_->selectAll();
	});

	populate_sources();

	connect(&refresh_timer_, SIGNAL(timeout()), this, SLOT(refresh()));
	refresh_timer_.start(RefreshInterval);
	last_rebuild_.start();
}

ViewType View::get_type() const
{
	return ViewTypeTerminal;
}

void View::add_decode_signal(shared_ptr<data::DecodeSignal> signal)
{
	ViewBase::add_decode_signal(signal);
	populate_sources();
}

void View::remove_decode_signal(shared_ptr<data::DecodeSignal> signal)
{
	ViewBase::remove_decode_signal(signal);
	populate_sources();
}

void View::clear_decode_signals()
{
	ViewBase::clear_decode_signals();
	populate_sources();
}

void View::populate_sources()
{
	const int current = source_selector_->currentIndex();

	source_selector_->clear();
	source_selector_->addItem(tr("First output of every decoder"), AllSources);

	const vector<Source> sources = list_sources(decode_signals_);
	for (size_t i = 0; i < sources.size(); i++)
		source_selector_->addItem(sources[i].label, (int)i);

	if ((current >= 0) && (current < source_selector_->count()))
		source_selector_->setCurrentIndex(current);

	update_text();
}

bool View::select_decoder(const data::DecodeSignal *signal)
{
	// Decoders are stacked onto a signal after the view learns of it.
	populate_sources();

	const vector<Source> sources = list_sources(decode_signals_);
	for (size_t i = 0; i < sources.size(); i++)
		if (sources[i].signal == signal) {
			source_selector_->setCurrentIndex((int)i + 1);
			update_text();
			return true;
		}

	return false;
}

void View::set_follow(bool follow)
{
	follow_->setChecked(follow);
}

bool View::follow() const
{
	return follow_->isChecked();
}

void View::on_source_changed()
{
	update_text();
}

void View::on_settings_changed()
{
	update_text();
}

vector<View::Source> View::selected_sources() const
{
	const int selected = source_selector_->currentData().toInt();
	const vector<Source> sources = list_sources(decode_signals_);
	vector<Source> result;

	for (size_t i = 0; i < sources.size(); i++)
		if ((selected == AllSources) ? (sources[i].class_id == 0) :
			((int)i == selected))
			result.push_back(sources[i]);

	return result;
}

uint64_t View::chunk_count() const
{
	uint64_t count = 0;
	for (const Source &source : selected_sources())
		count += source.signal->get_binary_data_chunk_count(current_segment_,
			source.decoder, source.class_id);
	return count;
}

double View::samplerate() const
{
	const double rate = session_.get_samplerate();
	return (rate > 0) ? rate : 1;
}

void View::reset_text()
{
	text_->clear();
	rendered_ = 0;
	state_ = data::TextState();
	line_samples_.clear();
	at_line_start_ = true;
	line_text_start_ = 0;
	overwrite_at_ = -1;
	pending_.clear();
	pending_style_ = TextStyle();
}

void View::update_text()
{
	const vector<Source> sources = selected_sources();
	single_source_ = (source_selector_->currentData().toInt() != AllSources);

	vector<data::TerminalEvent> events;
	for (const Source &source : sources) {
		const data::DecodeBinaryClass *const binary_class =
			source.signal->get_binary_data_class(current_segment_,
				source.decoder, source.class_id);
		if (!binary_class)
			continue;

		const size_t count = source.signal->get_binary_data_chunk_count(
			current_segment_, source.decoder, source.class_id);
		for (size_t chunk = 0; chunk < count; chunk++)
			events.push_back({binary_class->chunks[chunk].sample,
				binary_class->chunks[chunk].data});
	}

	std::stable_sort(events.begin(), events.end(),
		[](const data::TerminalEvent &a, const data::TerminalEvent &b) {
			return a.sample < b.sample;
		});

	bytes_.clear();
	samples_.clear();
	for (const data::TerminalEvent &event : events) {
		bytes_.insert(bytes_.end(), event.bytes.begin(), event.bytes.end());
		samples_.insert(samples_.end(), event.bytes.size(), event.sample);
	}

	last_chunk_count_ = chunk_count();
	last_rebuild_.restart();
	reset_text();

	const TextEncoding encoding = (TextEncoding)encoding_->currentData().toInt();
	if (encoding == TextEncoding::Hex) {
		appending_ = true;
		text_->setPlainText(data::bytes_to_text(bytes_, encoding,
			EscapeMode::Keep));
		for (size_t i = 0; i < bytes_.size(); i += HexLineBytes)
			line_samples_.push_back(samples_[i]);
		rendered_ = bytes_.size();
		appending_ = false;
		if (follow_->isChecked())
			scroll_to_end();
		return;
	}

	render_new(session_.get_capture_state() == Session::Stopped);
}

void View::refresh()
{
	if (!isVisible())
		return;

	// A decoder stacked onto a known signal adds outputs without notice.
	if (list_sources(decode_signals_).size() + 1 != (size_t)source_selector_->count())
		populate_sources();

	const uint64_t count = chunk_count();
	const bool stopped = session_.get_capture_state() == Session::Stopped;
	const bool hex = (TextEncoding)encoding_->currentData().toInt() ==
		TextEncoding::Hex;

	if (count == last_chunk_count_) {
		// Bytes held back for a later chunk are shown once the capture ends.
		if (stopped && !hex && (rendered_ < bytes_.size()))
			render_new(true);
		return;
	}

	if (!single_source_ || hex || (count < last_chunk_count_)) {
		if ((count < last_chunk_count_) ||
			(last_rebuild_.elapsed() >= RebuildInterval) || stopped)
			update_text();
		return;
	}

	// One source: its chunks arrive in sample order, so new ones are appended.
	const Source source = selected_sources().front();
	const data::DecodeBinaryClass *const binary_class =
		source.signal->get_binary_data_class(current_segment_, source.decoder,
			source.class_id);
	if (!binary_class)
		return;

	for (uint64_t chunk = last_chunk_count_; chunk < count; chunk++) {
		const data::DecodeBinaryDataChunk &data = binary_class->chunks[chunk];
		bytes_.insert(bytes_.end(), data.data.begin(), data.data.end());
		samples_.insert(samples_.end(), data.data.size(), data.sample);
	}
	last_chunk_count_ = count;

	render_new(stopped);
}

void View::render_new(bool final)
{
	appending_ = true;

	const TextEncoding encoding = (TextEncoding)encoding_->currentData().toInt();
	const EscapeMode escapes = (EscapeMode)escapes_->currentData().toInt();

	rendered_ = data::convert_bytes(bytes_, rendered_, bytes_.size(), encoding,
		escapes, state_, [this](const QString &piece, const TextStyle &style,
			size_t byte_index) {
			append_piece(piece, style, byte_index);
		}, !final);
	flush_pending();

	appending_ = false;

	if (follow_->isChecked())
		scroll_to_end();
}

QTextCharFormat View::format_for(const TextStyle &style) const
{
	QTextCharFormat format;
	if (style.foreground >= 0)
		format.setForeground(Colours[style.foreground & 15]);
	if (style.background >= 0)
		format.setBackground(Colours[style.background & 15]);
	if (style.bold)
		format.setFontWeight(QFont::Bold);
	return format;
}

void View::flush_pending()
{
	if (pending_.isEmpty())
		return;

	QTextCursor cursor(text_->document());
	cursor.movePosition(QTextCursor::End);
	cursor.insertText(pending_, format_for(pending_style_));
	pending_.clear();
}

void View::append_piece(const QString &piece, const TextStyle &style,
	size_t byte_index)
{
	// A CR or backspace at the start of a line changes nothing.
	if (((piece == "\r") || (piece == "\b")) && at_line_start_)
		return;

	if (at_line_start_) {
		flush_pending();
		const uint64_t sample = samples_[byte_index];
		line_samples_.push_back(sample);

		if (timestamps_->isChecked() && (piece != "\n")) {
			QTextCharFormat format;
			format.setForeground(QColor(0x88, 0x8a, 0x85));
			QTextCursor cursor(text_->document());
			cursor.movePosition(QTextCursor::End);
			cursor.insertText(QString("[%1] ").arg(sample / samplerate(), 12,
				'f', 6), format);
		}
		QTextCursor end(text_->document());
		end.movePosition(QTextCursor::End);
		line_text_start_ = end.position();
		at_line_start_ = false;
	}

	if (piece == "\n") {
		flush_pending();
		QTextCursor cursor(text_->document());
		cursor.movePosition(QTextCursor::End);
		cursor.insertText("\n", QTextCharFormat());
		at_line_start_ = true;
		overwrite_at_ = -1;
		return;
	}

	// After a CR or backspace the text overwrites the line, as on a
	// terminal.
	if (piece == "\r") {
		flush_pending();
		overwrite_at_ = line_text_start_;
		return;
	}
	if (piece == "\b") {
		flush_pending();
		if (overwrite_at_ < 0) {
			QTextCursor end(text_->document());
			end.movePosition(QTextCursor::End);
			overwrite_at_ = end.position();
		}
		if (overwrite_at_ > line_text_start_)
			overwrite_at_--;
		return;
	}

	if (overwrite_at_ >= 0) {
		QTextCursor cursor(text_->document());
		cursor.movePosition(QTextCursor::End);
		const int end = cursor.position();
		if (overwrite_at_ < end) {
			cursor.setPosition(overwrite_at_);
			cursor.setPosition(std::min(end, overwrite_at_ + (int)piece.size()),
				QTextCursor::KeepAnchor);
			cursor.insertText(piece, format_for(style));
			overwrite_at_ = cursor.atEnd() ? -1 : cursor.position();
			return;
		}
		overwrite_at_ = -1;
	}

	if (style != pending_style_) {
		flush_pending();
		pending_style_ = style;
	}
	pending_ += piece;
}

QString View::text() const
{
	return text_->toPlainText();
}

bool View::line_sample(int line, uint64_t &sample) const
{
	if ((line < 0) || ((size_t)line >= line_samples_.size()))
		return false;

	sample = line_samples_[line];
	return true;
}

bool View::jump_to_line(int line)
{
	uint64_t first = 0, next = 0;
	if (!line_sample(line, first))
		return false;
	if (!line_sample(line + 1, next))
		next = first;

	const shared_ptr<trace::View> trace =
		dynamic_pointer_cast<trace::View>(session_.main_view());
	if (!trace)
		return false;

	pv::util::Timestamp start = pv::util::Timestamp(first) / samplerate();
	pv::util::Timestamp end = pv::util::Timestamp(next) / samplerate();
	trace->set_cursors(start, end);
	trace->show_cursors(true);
	trace->center_cursors();
	return true;
}

void View::scroll_to_end()
{
	QScrollBar *const bar = text_->verticalScrollBar();
	const bool was_appending = appending_;
	appending_ = true;
	bar->setValue(bar->maximum());
	appending_ = was_appending;
}

void View::on_scrolled(int value)
{
	if (!appending_ && follow_->isChecked() &&
		(value < text_->verticalScrollBar()->maximum()))
		follow_->setChecked(false);
}

void View::on_find_next()
{
	const QString wanted = find_->text();
	if (wanted.isEmpty())
		return;

	if (!text_->find(wanted)) {
		text_->moveCursor(QTextCursor::Start);
		text_->find(wanted);
	}
}

void View::on_find_previous()
{
	const QString wanted = find_->text();
	if (wanted.isEmpty())
		return;

	if (!text_->find(wanted, QTextDocument::FindBackward)) {
		text_->moveCursor(QTextCursor::End);
		text_->find(wanted, QTextDocument::FindBackward);
	}
}

void View::on_copy_all()
{
	QApplication::clipboard()->setText(text_->toPlainText());
}

void View::on_save()
{
	const QString path = QFileDialog::getSaveFileName(this, tr("Save text"),
		QString(), tr("Text files (*.txt *.log);;All files (*)"));
	if (path.isEmpty())
		return;

	QFile file(path);
	const QByteArray data = text_->toPlainText().toUtf8();
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
		(file.write(data) != data.size()))
		QMessageBox::warning(this, tr("Save text"),
			tr("The file %1 could not be written.").arg(path));
}

void View::on_selection_changed()
{
	const QTextCursor cursor = text_->textCursor();
	uint64_t first = 0, last = 0;

	if (!cursor.hasSelection() ||
		!line_sample(text_->document()->findBlock(cursor.selectionStart())
			.blockNumber(), first) ||
		!line_sample(text_->document()->findBlock(cursor.selectionEnd())
			.blockNumber(), last)) {
		selection_->clear();
		return;
	}

	selection_->setText(tr("  Selection: %1 s to %2 s").arg(
		first / samplerate(), 0, 'f', 6).arg(last / samplerate(), 0, 'f', 6));
}

bool View::eventFilter(QObject *object, QEvent *event)
{
	if ((object == text_) && (event->type() == QEvent::KeyPress) &&
		(static_cast<QKeyEvent*>(event)->key() == Qt::Key_End))
		set_follow(true);

	if ((object == text_->viewport()) &&
		(event->type() == QEvent::MouseButtonDblClick)) {
		const QMouseEvent *const mouse = static_cast<QMouseEvent*>(event);
		jump_to_line(text_->cursorForPosition(mouse->pos()).blockNumber());
	}

	return ViewBase::eventFilter(object, event);
}

} // namespace terminal
} // namespace views
} // namespace pv
