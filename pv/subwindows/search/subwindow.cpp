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

#include "subwindow.hpp"

#include <QGroupBox>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <pv/session.hpp>
#include <pv/util.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicanalysis.hpp>
#include <pv/data/logicsegment.hpp>
#include <pv/data/signalbase.hpp>
#include <pv/views/trace/flag.hpp>
#include <pv/views/trace/view.hpp>

using std::dynamic_pointer_cast;
using std::shared_ptr;

using pv::data::logicanalysis::Pattern;
using pv::data::logicanalysis::PatternCondition;

namespace pv {
namespace subwindows {
namespace search {

SubWindow::SubWindow(Session &session, QWidget *parent) :
	SubWindowBase(session, parent),
	has_last_match_(false),
	last_match_(0),
	updating_(false)
{
	QVBoxLayout *const layout = new QVBoxLayout(this);

	QGroupBox *const pattern_box = new QGroupBox(tr("Pattern"), this);
	QVBoxLayout *const pattern_layout = new QVBoxLayout(pattern_box);
	QScrollArea *const scroll_area = new QScrollArea(pattern_box);
	QWidget *const channel_widget = new QWidget(scroll_area);
	channel_layout_ = new QFormLayout(channel_widget);
	scroll_area->setWidget(channel_widget);
	scroll_area->setWidgetResizable(true);
	pattern_layout->addWidget(scroll_area);
	layout->addWidget(pattern_box);

	QHBoxLayout *const start_row = new QHBoxLayout();
	start_selector_ = new QComboBox(this);
	start_row->addWidget(new QLabel(tr("Start from"), this));
	start_row->addWidget(start_selector_, 1);
	layout->addLayout(start_row);

	QHBoxLayout *const button_row = new QHBoxLayout();
	QPushButton *const previous = new QPushButton(tr("Previous"), this);
	QPushButton *const next = new QPushButton(tr("Next"), this);
	button_row->addWidget(previous);
	button_row->addWidget(next);
	layout->addLayout(button_row);

	status_ = new QLabel(this);
	status_->setWordWrap(true);
	layout->addWidget(status_);

	connect(previous, SIGNAL(clicked()), this, SLOT(on_previous()));
	connect(next, SIGNAL(clicked()), this, SLOT(on_next()));
	connect(start_selector_, SIGNAL(activated(int)), this, SLOT(on_start_changed()));
	connect(&session_, SIGNAL(analysis_setup_restored()), this, SLOT(rebuild()));

	rebuild();
}

int SubWindow::minimum_width() const
{
	return 260;
}

shared_ptr<views::trace::View> SubWindow::trace_view() const
{
	return dynamic_pointer_cast<views::trace::View>(session_.main_view());
}

void SubWindow::populate_start_selector()
{
	const QString current = session_.search_setup().start_marker;

	start_selector_->clear();
	start_selector_->addItem(tr("View position"), QString());

	const shared_ptr<views::trace::View> view = trace_view();
	if (view)
		for (const shared_ptr<views::trace::Flag> &flag : view->flags())
			start_selector_->addItem(tr("Marker %1").arg(flag->get_text()),
				flag->get_text());

	const int index = start_selector_->findData(current);
	start_selector_->setCurrentIndex((index >= 0) ? index : 0);
}

void SubWindow::rebuild()
{
	updating_ = true;

	while (QLayoutItem *const item = channel_layout_->takeAt(0)) {
		delete item->widget();
		delete item;
	}
	condition_selectors_.clear();

	const SearchSetup &setup = session_.search_setup();

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
		if (base->type() != data::SignalBase::LogicChannel)
			continue;

		QComboBox *const selector = new QComboBox(this);
		selector->addItem(tr("X (don't care)"), (int)PatternCondition::DontCare);
		selector->addItem(tr("0 (low)"), (int)PatternCondition::Low);
		selector->addItem(tr("1 (high)"), (int)PatternCondition::High);
		selector->addItem(tr("R (rising edge)"), (int)PatternCondition::Rising);
		selector->addItem(tr("F (falling edge)"), (int)PatternCondition::Falling);
		selector->addItem(tr("C (either edge)"), (int)PatternCondition::Either);

		const auto iter = setup.conditions.find(base->internal_name());
		if (iter != setup.conditions.end()) {
			const int index = selector->findData(iter->second);
			if (index >= 0)
				selector->setCurrentIndex(index);
		}

		connect(selector, SIGNAL(activated(int)), this, SLOT(on_condition_changed()));

		channel_layout_->addRow(base->name(), selector);
		condition_selectors_[base->internal_name()] = selector;
	}

	populate_start_selector();

	has_last_match_ = false;
	updating_ = false;
}

void SubWindow::on_signals_changed()
{
	rebuild();
}

void SubWindow::on_condition_changed()
{
	if (updating_)
		return;

	SearchSetup &setup = session_.search_setup();
	setup.conditions.clear();

	for (const auto &entry : condition_selectors_) {
		const int condition = entry.second->currentData().toInt();
		if (condition != (int)PatternCondition::DontCare)
			setup.conditions[entry.first] = condition;
	}

	has_last_match_ = false;
}

void SubWindow::on_start_changed()
{
	session_.search_setup().start_marker =
		start_selector_->currentData().toString();
	has_last_match_ = false;
}

bool SubWindow::search(bool forward, uint64_t from, uint64_t &match) const
{
	const shared_ptr<views::trace::View> view = trace_view();
	const uint32_t segment_id = view ? view->current_segment() : 0;

	Pattern pattern;
	shared_ptr<data::LogicSegment> segment;

	for (const shared_ptr<data::SignalBase> &base : session_.signalbases()) {
		if ((base->type() != data::SignalBase::LogicChannel) || !base->logic_data())
			continue;

		const auto iter =
			session_.search_setup().conditions.find(base->internal_name());
		if (iter == session_.search_setup().conditions.end())
			continue;

		const auto &segments = base->logic_data()->logic_segments();
		if (segment_id >= segments.size())
			return false;

		segment = segments[segment_id];
		pattern[base->index()] = (PatternCondition)iter->second;
	}

	if (!segment)
		return false;

	try {
		return data::logicanalysis::search_pattern(*segment, pattern, from,
			forward, match);
	} catch (data::DiscardedSamples&) {
		return false;
	}
}

void SubWindow::run_search(bool forward)
{
	const shared_ptr<views::trace::View> view = trace_view();
	if (!view)
		return;

	if (session_.search_setup().conditions.empty()) {
		status_->setText(tr("Set a condition for at least one channel."));
		return;
	}

	const double samplerate = session_.get_samplerate();
	uint64_t from = view->center_sample();

	if (has_last_match_) {
		from = last_match_;
	} else if (!session_.search_setup().start_marker.isEmpty()) {
		for (const shared_ptr<views::trace::Flag> &flag : view->flags())
			if (flag->get_text() == session_.search_setup().start_marker) {
				const double time = flag->time().convert_to<double>();
				from = (time <= 0) ? 0 : (uint64_t)(time * samplerate + 0.5);
			}
	}

	uint64_t match = 0;
	if (!search(forward, from, match)) {
		status_->setText(forward ?
			tr("No match after sample %1.").arg(from) :
			tr("No match before sample %1.").arg(from));
		return;
	}

	has_last_match_ = true;
	last_match_ = match;

	view->focus_on_range(match, match);

	status_->setText(tr("Match at sample %1 (%2).").arg(
		QString::number(match),
		pv::util::format_time_si(pv::util::Timestamp(match / samplerate),
			pv::util::SIPrefix::unspecified, 6, "s", false)));
}

void SubWindow::on_next()
{
	run_search(true);
}

void SubWindow::on_previous()
{
	run_search(false);
}

} // namespace search
} // namespace subwindows
} // namespace pv
