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

#include <QFontDatabase>
#include <QLabel>
#include <QMainWindow>
#include <QToolBar>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/data/decodesignal.hpp>
#include <pv/data/terminaltext.hpp>
#include <pv/data/decode/decoder.hpp>

using std::shared_ptr;
using std::vector;

using pv::data::DecodeSignal;
using pv::data::decode::Decoder;

namespace pv {
namespace views {
namespace terminal {

static const int RefreshInterval = 300;
static const int AllSources = -1;

struct Source
{
	const DecodeSignal *signal;
	const Decoder *decoder;
	uint32_t class_id;
	QString label;
};

static vector<Source> list_sources(
	const vector< shared_ptr<DecodeSignal> > &signals)
{
	vector<Source> sources;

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
	text_(new QPlainTextEdit(this)),
	last_chunk_count_(0)
{
	QVBoxLayout *const layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(text_);

	text_->setReadOnly(true);
	text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

	if (parent) {
		QToolBar *const toolbar = new QToolBar();
		toolbar->setContextMenuPolicy(Qt::PreventContextMenu);
		parent->addToolBar(toolbar);
		toolbar->addWidget(new QLabel(tr("Source:")));
		toolbar->addWidget(source_selector_);
	}

	connect(source_selector_, SIGNAL(activated(int)),
		this, SLOT(on_source_changed()));

	populate_sources();

	connect(&refresh_timer_, SIGNAL(timeout()), this, SLOT(refresh()));
	refresh_timer_.start(RefreshInterval);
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

void View::on_source_changed()
{
	update_text();
}

uint64_t View::chunk_count() const
{
	uint64_t count = 0;
	for (const Source &source : list_sources(decode_signals_))
		count += source.signal->get_binary_data_chunk_count(current_segment_,
			source.decoder, source.class_id);
	return count;
}

void View::refresh()
{
	if (isVisible() && (chunk_count() != last_chunk_count_))
		update_text();
}

void View::update_text()
{
	last_chunk_count_ = chunk_count();

	const int selected = source_selector_->currentData().toInt();
	const vector<Source> sources = list_sources(decode_signals_);

	vector<data::TerminalEvent> events;
	for (size_t i = 0; i < sources.size(); i++) {
		const Source &source = sources[i];
		if ((selected == AllSources) ? (source.class_id != 0) : ((int)i != selected))
			continue;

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

	text_->setPlainText(
		QString::fromStdString(data::render_terminal_text(events)));
}

QString View::text() const
{
	return text_->toPlainText();
}

} // namespace terminal
} // namespace views
} // namespace pv
