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

#ifndef RISETIME_PV_DATA_LOGICANALYSIS_HPP
#define RISETIME_PV_DATA_LOGICANALYSIS_HPP

#include <cstdint>
#include <map>
#include <vector>

namespace pv {
namespace data {

class LogicSegment;

namespace logicanalysis {

enum class EdgeType {
	Rising,
	Falling,
	Either
};

struct PulseMeasurement
{
	bool valid;
	bool has_period;
	uint64_t pulse_start;
	uint64_t pulse_end;
	uint64_t period_end;

	uint64_t width_samples() const;
	uint64_t period_samples() const;
	double width(double samplerate) const;
	double period(double samplerate) const;
	double frequency(double samplerate) const;
	double duty_cycle() const;
};

struct EdgeCount
{
	uint64_t rising;
	uint64_t falling;
};

struct RangeMetrics
{
	bool valid;
	EdgeCount edges;
	bool has_frequency;
	double frequency;
	double duty_cycle;
	uint64_t min_high;
	uint64_t max_high;
	uint64_t min_low;
	uint64_t max_low;
};

struct EdgeDistance
{
	bool valid;
	uint64_t first_edge;
	uint64_t second_edge;
};

enum class PatternCondition {
	DontCare,
	Low,
	High,
	Rising,
	Falling,
	Either
};

typedef std::map<unsigned int, PatternCondition> Pattern;

bool next_edge(LogicSegment &segment, int channel, uint64_t from,
	uint64_t &edge);

bool previous_edge(LogicSegment &segment, int channel, uint64_t from,
	uint64_t &edge);

bool next_edge_of_type(LogicSegment &segment, int channel, EdgeType type,
	uint64_t from, uint64_t &edge);

PulseMeasurement measure_pulse(LogicSegment &segment, int channel,
	uint64_t sample);

EdgeCount count_edges(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end);

RangeMetrics range_metrics(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end, double samplerate);

struct PulseWidths
{
	bool valid;
	uint64_t edges;
	uint64_t high_samples;  ///< Samples spent high in the range.
	uint64_t samples;       ///< Samples in the range.
	std::vector<uint64_t> widths; ///< Complete pulses, in samples.
	uint64_t leading;   ///< Samples before the first edge (all, without one).
	uint64_t trailing;  ///< Samples after the last edge.
};

/**
 * Widths of the complete pulses (from one edge to the next) of a channel
 * in [start, end), at most limit of them, with edge and level counts over
 * the whole range.
 */
PulseWidths pulse_widths(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end, size_t limit);

struct EdgeList
{
	bool valid;
	bool initial_level;   ///< Level at start.
	uint64_t start;       ///< The range, clipped to the segment.
	uint64_t end;
	bool truncated;       ///< More than limit edges; end is cut back.
	std::vector<uint64_t> edges; ///< Samples at which the level changes.
};

/**
 * The edges of a channel in [start, end), at most limit of them. When
 * there are more, end is moved back to the last edge kept.
 */
EdgeList edge_list(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end, size_t limit);

EdgeDistance edge_distance(LogicSegment &segment, int first_channel,
	EdgeType first_type, int second_channel, EdgeType second_type,
	uint64_t from);

bool search_pattern(const LogicSegment &segment, const Pattern &pattern,
	uint64_t from, bool forward, uint64_t &match);

struct PatternStarts
{
	uint64_t total;               ///< Starts in the whole range.
	std::vector<uint64_t> starts; ///< The first limit of them.
};

/**
 * The samples in [start, end) where the pattern starts to hold: for level
 * conditions the first sample of each stretch where they hold (a stretch
 * that holds at start counts only if it begins there), for edges each
 * edge.
 */
PatternStarts find_pattern_starts(const LogicSegment &segment,
	const Pattern &pattern, uint64_t start, uint64_t end, size_t limit);

} // namespace logicanalysis
} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_LOGICANALYSIS_HPP
