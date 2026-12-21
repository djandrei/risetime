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

#include "logicanalysis.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#include "logicsegment.hpp"

using std::max;
using std::min;
using std::vector;

namespace pv {
namespace data {
namespace logicanalysis {

static const uint64_t BackwardWindow = 1024;
static const uint64_t CountWindow = 4 * 1024 * 1024;
static const uint64_t SearchBlock = 64 * 1024;

uint64_t PulseMeasurement::width_samples() const
{
	return pulse_end - pulse_start;
}

uint64_t PulseMeasurement::period_samples() const
{
	return period_end - pulse_start;
}

double PulseMeasurement::width(double samplerate) const
{
	return width_samples() / samplerate;
}

double PulseMeasurement::period(double samplerate) const
{
	return period_samples() / samplerate;
}

double PulseMeasurement::frequency(double samplerate) const
{
	return samplerate / period_samples();
}

double PulseMeasurement::duty_cycle() const
{
	return width_samples() * 100.0 / period_samples();
}

static bool sample_level(LogicSegment &segment, int channel, uint64_t sample)
{
	uint8_t data[8] = {0};
	segment.get_samples(sample, sample + 1, data);

	uint64_t value = 0;
	memcpy(&value, data, segment.unit_size());

	return (value >> channel) & 1;
}

bool next_edge(LogicSegment &segment, int channel, uint64_t from,
	uint64_t &edge)
{
	const uint64_t count = segment.get_sample_count();
	const uint64_t start = max(from, segment.first_sample());

	if (start + 1 >= count)
		return false;

	vector<LogicSegment::EdgePair> edges;
	segment.get_subsampled_edges(edges, start, count, 1.0f, channel, true);

	if (edges.empty())
		return false;

	edge = edges.front().first;
	return true;
}

bool previous_edge(LogicSegment &segment, int channel, uint64_t from,
	uint64_t &edge)
{
	const uint64_t count = segment.get_sample_count();
	const uint64_t first = segment.first_sample();

	if ((count == 0) || (from <= first))
		return false;

	const uint64_t end = min(from, count - 1);
	uint64_t window = BackwardWindow;
	uint64_t searched_from = end;

	while (searched_from > first) {
		const uint64_t start = (end - first > window) ? (end - window) : first;

		vector<LogicSegment::EdgePair> edges;
		segment.get_subsampled_edges(edges, start, searched_from, 1.0f,
			channel, false);

		if (edges.size() >= 3) {
			edge = edges[edges.size() - 2].first;
			return true;
		}

		searched_from = start;
		window *= 16;
	}

	return false;
}

bool next_edge_of_type(LogicSegment &segment, int channel, EdgeType type,
	uint64_t from, uint64_t &edge)
{
	uint64_t position = from;

	while (next_edge(segment, channel, position, position)) {
		const bool level = sample_level(segment, channel, position);

		if ((type == EdgeType::Either) ||
			((type == EdgeType::Rising) && level) ||
			((type == EdgeType::Falling) && !level)) {
			edge = position;
			return true;
		}
	}

	return false;
}

PulseMeasurement measure_pulse(LogicSegment &segment, int channel,
	uint64_t sample)
{
	PulseMeasurement result = {false, false, 0, 0, 0};

	const uint64_t count = segment.get_sample_count();
	const uint64_t first = segment.first_sample();

	if ((sample >= count) || (sample < first))
		return result;

	const bool has_previous =
		previous_edge(segment, channel, sample, result.pulse_start);
	if (!has_previous)
		result.pulse_start = first;

	if (!next_edge(segment, channel, sample, result.pulse_end)) {
		if (!has_previous)
			return result;

		result.pulse_end = count;
		result.valid = true;
		return result;
	}

	if (!next_edge(segment, channel, result.pulse_end, result.period_end))
		result.period_end = count;

	result.valid = true;
	result.has_period = true;
	return result;
}

EdgeCount count_edges(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end)
{
	EdgeCount result = {0, 0};

	const uint64_t count = segment.get_sample_count();
	if (count == 0)
		return result;

	start = max(start, segment.first_sample());
	end = min(end, count - 1);

	while (start < end) {
		const uint64_t window_end = min(end, start + CountWindow);

		vector<LogicSegment::EdgePair> edges;
		segment.get_subsampled_edges(edges, start, window_end, 1.0f,
			channel, false);

		for (size_t i = 1; i + 1 < edges.size(); i++) {
			if (edges[i].second)
				result.rising++;
			else
				result.falling++;
		}

		start = window_end;
	}

	return result;
}

RangeMetrics range_metrics(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end, double samplerate)
{
	RangeMetrics result = {false, {0, 0}, false, 0, 0, 0, 0, 0, 0};

	const uint64_t count = segment.get_sample_count();
	if (count == 0)
		return result;

	start = max(start, segment.first_sample());
	end = min(end, count - 1);
	if (start >= end)
		return result;

	result.valid = true;

	bool level = sample_level(segment, channel, start);
	bool have_edge = false;
	uint64_t last_edge = start;
	uint64_t high_samples = 0;
	uint64_t first_rising = 0, last_rising = 0;

	uint64_t position = start;
	while (position < end) {
		const uint64_t window_end = min(end, position + CountWindow);

		vector<LogicSegment::EdgePair> edges;
		segment.get_subsampled_edges(edges, position, window_end, 1.0f,
			channel, false);

		for (size_t i = 1; i + 1 < edges.size(); i++) {
			const uint64_t edge = edges[i].first;
			const uint64_t duration = edge - last_edge;

			if (level)
				high_samples += duration;

			if (have_edge) {
				uint64_t &shortest = level ? result.min_high : result.min_low;
				uint64_t &longest = level ? result.max_high : result.max_low;
				if ((shortest == 0) || (duration < shortest))
					shortest = duration;
				longest = max(longest, duration);
			}

			level = edges[i].second;
			if (level) {
				if (result.edges.rising == 0)
					first_rising = edge;
				last_rising = edge;
				result.edges.rising++;
			} else
				result.edges.falling++;

			last_edge = edge;
			have_edge = true;
		}

		position = window_end;
	}

	if (level)
		high_samples += end - last_edge;

	result.duty_cycle = (double)high_samples / (end - start);

	if ((result.edges.rising >= 2) && (last_rising > first_rising)) {
		result.has_frequency = true;
		result.frequency = (result.edges.rising - 1) * samplerate /
			(last_rising - first_rising);
	}

	return result;
}

PulseWidths pulse_widths(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end, size_t limit)
{
	PulseWidths result = {false, 0, 0, 0, {}, 0, 0};

	const uint64_t count = segment.get_sample_count();
	if (count == 0)
		return result;

	start = max(start, segment.first_sample());
	end = min(end, count - 1);
	if (start >= end)
		return result;

	result.valid = true;
	result.samples = end - start;

	bool level = sample_level(segment, channel, start);
	bool have_edge = false;
	uint64_t last_edge = start;

	uint64_t position = start;
	while (position < end) {
		const uint64_t window_end = min(end, position + CountWindow);

		vector<LogicSegment::EdgePair> edges;
		segment.get_subsampled_edges(edges, position, window_end, 1.0f,
			channel, false);

		for (size_t i = 1; i + 1 < edges.size(); i++) {
			const uint64_t edge = edges[i].first;
			if (level)
				result.high_samples += edge - last_edge;
			if (have_edge && (result.widths.size() < limit))
				result.widths.push_back(edge - last_edge);
			if (!have_edge)
				result.leading = edge - start;

			level = edges[i].second;
			last_edge = edge;
			have_edge = true;
			result.edges++;
		}

		position = window_end;
	}

	if (level)
		result.high_samples += end - last_edge;
	if (have_edge)
		result.trailing = end - last_edge;
	else
		result.leading = end - start;

	return result;
}

EdgeList edge_list(LogicSegment &segment, int channel, uint64_t start,
	uint64_t end, size_t limit)
{
	EdgeList result = {false, false, 0, 0, false, {}};

	const uint64_t count = segment.get_sample_count();
	if (count == 0)
		return result;

	start = max(start, segment.first_sample());
	end = min(end, count);
	if (start >= end)
		return result;

	result.valid = true;
	result.start = start;
	result.end = end;
	result.initial_level = sample_level(segment, channel, start);
	bool level = result.initial_level;

	const auto add = [&](uint64_t edge) {
		if (result.edges.size() >= limit) {
			result.truncated = true;
			result.end = result.edges.back() + 1;
			return false;
		}
		result.edges.push_back(edge);
		level = !level;
		return true;
	};

	uint64_t position = start;
	while (position < end) {
		const uint64_t window_end = min(end, position + CountWindow);

		// A window reports the level at its first sample, not an edge
		// there; the level tells whether one was missed.
		if ((position > start) && (sample_level(segment, channel, position) != level))
			if (!add(position))
				return result;

		vector<LogicSegment::EdgePair> edges;
		segment.get_subsampled_edges(edges, position, window_end, 1.0f,
			channel, false);

		// Only edges inside the window: it can also report its first and
		// end sample.
		for (size_t i = 1; i + 1 < edges.size(); i++)
			if ((edges[i].first > position) && (edges[i].first < window_end) &&
				!add(edges[i].first))
				return result;

		position = window_end;
	}

	return result;
}

EdgeDistance edge_distance(LogicSegment &segment, int first_channel,
	EdgeType first_type, int second_channel, EdgeType second_type,
	uint64_t from)
{
	EdgeDistance result = {false, 0, 0};

	if (!next_edge_of_type(segment, first_channel, first_type, from,
		result.first_edge))
		return result;

	if (!next_edge_of_type(segment, second_channel, second_type,
		result.first_edge, result.second_edge))
		return result;

	result.valid = true;
	return result;
}

namespace {

/// A pattern as bit masks over one sample and the one before it.
struct PatternMatcher
{
	uint64_t level_mask = 0, level_value = 0;
	uint64_t rise_mask = 0, fall_mask = 0, either_mask = 0;
	bool has_edges = false;

	explicit PatternMatcher(const Pattern &pattern)
	{
		for (const auto &entry : pattern) {
			const uint64_t bit = UINT64_C(1) << entry.first;

			switch (entry.second) {
			case PatternCondition::Low:
				level_mask |= bit;
				break;
			case PatternCondition::High:
				level_mask |= bit;
				level_value |= bit;
				break;
			case PatternCondition::Rising:
				rise_mask |= bit;
				break;
			case PatternCondition::Falling:
				fall_mask |= bit;
				break;
			case PatternCondition::Either:
				either_mask |= bit;
				break;
			case PatternCondition::DontCare:
				break;
			}
		}
		has_edges = rise_mask || fall_mask || either_mask;
	}

	bool empty() const { return !level_mask && !has_edges; }

	bool matches(uint64_t value, uint64_t previous) const
	{
		if ((value & level_mask) != level_value)
			return false;

		const uint64_t changed = value ^ previous;
		return ((changed & value & rise_mask) == rise_mask) &&
			((changed & previous & fall_mask) == fall_mask) &&
			((changed & either_mask) == either_mask);
	}
};

} // namespace

bool search_pattern(const LogicSegment &segment, const Pattern &pattern,
	uint64_t from, bool forward, uint64_t &match)
{
	const PatternMatcher matcher(pattern);
	if (matcher.empty())
		return false;
	const bool has_edges = matcher.has_edges;

	const uint64_t count = segment.get_sample_count();
	const uint64_t first = segment.first_sample();
	const unsigned int unit_size = segment.unit_size();
	const uint64_t lowest = has_edges ? (first + 1) : first;

	if (count <= lowest)
		return false;

	const auto matches = [&](uint64_t value, uint64_t previous) {
		return matcher.matches(value, previous);
	};

	const auto unpack = [&](const uint8_t *ptr) {
		uint64_t value = 0;
		memcpy(&value, ptr, unit_size);
		return value;
	};

	vector<uint8_t> buffer((SearchBlock + 1) * unit_size);

	if (forward) {
		uint64_t position = max(from + 1, lowest);

		while (position < count) {
			const uint64_t block_end = min(count, position + SearchBlock);
			const uint64_t read_start = has_edges ? (position - 1) : position;

			segment.get_samples(read_start, block_end, buffer.data());

			const uint8_t *ptr = buffer.data();
			uint64_t previous = 0;
			if (has_edges) {
				previous = unpack(ptr);
				ptr += unit_size;
			}

			for (uint64_t i = position; i < block_end; i++) {
				const uint64_t value = unpack(ptr);
				ptr += unit_size;

				if (matches(value, previous)) {
					match = i;
					return true;
				}
				previous = value;
			}

			position = block_end;
		}

		return false;
	}

	if (from <= lowest)
		return false;

	uint64_t position = min(from, count);

	while (position > lowest) {
		const uint64_t block_start =
			(position - lowest > SearchBlock) ? (position - SearchBlock) : lowest;
		const uint64_t read_start = has_edges ? (block_start - 1) : block_start;

		segment.get_samples(read_start, position, buffer.data());

		const unsigned int offset = has_edges ? 1 : 0;
		for (uint64_t i = position; i > block_start; i--) {
			const uint64_t index = i - 1;
			const uint64_t value =
				unpack(buffer.data() + (index - read_start) * unit_size);
			const uint64_t previous = has_edges ?
				unpack(buffer.data() + (index - read_start - offset) * unit_size) : 0;

			if (matches(value, previous)) {
				match = index;
				return true;
			}
		}

		position = block_start;
	}

	return false;
}

PatternStarts find_pattern_starts(const LogicSegment &segment,
	const Pattern &pattern, uint64_t start, uint64_t end, size_t limit)
{
	PatternStarts result = {0, {}};
	const PatternMatcher matcher(pattern);
	if (matcher.empty())
		return result;

	const uint64_t count = segment.get_sample_count();
	const unsigned int unit_size = segment.unit_size();
	// An edge needs the sample before it.
	start = max(start, segment.first_sample() + (matcher.has_edges ? 1 : 0));
	end = min(end, count);
	if (start >= end)
		return result;

	const auto unpack = [&](const uint8_t *ptr) {
		uint64_t value = 0;
		memcpy(&value, ptr, unit_size);
		return value;
	};

	vector<uint8_t> buffer((SearchBlock + 1) * unit_size);
	bool held = false; // the pattern held at the sample before
	uint64_t position = start;
	while (position < end) {
		const uint64_t block_end = min(end, position + SearchBlock);
		// One sample before the block: for edges, and to know whether a
		// level pattern already held there.
		const uint64_t read_start = (position > segment.first_sample()) ?
			position - 1 : position;
		segment.get_samples(read_start, block_end, buffer.data());

		const uint8_t *ptr = buffer.data();
		uint64_t previous = 0;
		if (read_start < position) {
			previous = unpack(ptr);
			ptr += unit_size;
			if (position == start)
				held = !matcher.has_edges && matcher.matches(previous, 0);
		}

		for (uint64_t i = position; i < block_end; i++) {
			const uint64_t value = unpack(ptr);
			ptr += unit_size;

			const bool now = matcher.matches(value, previous);
			if (now && !held) {
				result.total++;
				if (result.starts.size() < limit)
					result.starts.push_back(i);
			}
			held = now;
			previous = value;
		}

		position = block_end;
	}

	return result;
}

} // namespace logicanalysis
} // namespace data
} // namespace pv
