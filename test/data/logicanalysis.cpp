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

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <pv/data/logic.hpp>
#include <pv/data/logicanalysis.hpp>
#include <pv/data/logicsegment.hpp>

using pv::data::Logic;
using pv::data::LogicSegment;

using namespace pv::data::logicanalysis;

using std::make_shared;
using std::shared_ptr;
using std::vector;

namespace {

const uint64_t Total = 300000;

uint16_t synthetic(uint64_t i)
{
	uint16_t value = 0;

	if ((i / 3) & 1)
		value |= 1 << 0;
	if ((i / 1000) & 1)
		value |= 1 << 1;
	if ((i / 70000) & 1)
		value |= 1 << 2;
	if ((i >= 123456) && (i < 123460))
		value |= 1 << 3;
	if ((i % 10) < 3)
		value |= 1 << 4;
	if ((i / 4096) & 1)
		value |= 1 << 9;

	return value;
}

struct Fixture
{
	Fixture() :
		owner(16),
		segment(make_shared<LogicSegment>(owner, 0, 2, 1000000)),
		data(Total)
	{
		for (uint64_t i = 0; i < Total; i++)
			data[i] = synthetic(i);

		for (uint64_t i = 0; i < Total; i += 7777) {
			const uint64_t count = std::min((uint64_t)7777, Total - i);
			segment->append_payload(data.data() + i, count * 2);
		}
	}

	bool level(int channel, uint64_t i) const
	{
		return (data[i] >> channel) & 1;
	}

	bool is_edge(int channel, uint64_t i) const
	{
		return (i > 0) && (i < Total) && (level(channel, i) != level(channel, i - 1));
	}

	bool brute_next(int channel, uint64_t from, uint64_t &edge) const
	{
		for (uint64_t i = from + 1; i < Total; i++)
			if (is_edge(channel, i)) {
				edge = i;
				return true;
			}
		return false;
	}

	bool brute_previous(int channel, uint64_t from, uint64_t &edge) const
	{
		for (uint64_t i = std::min(from, Total - 1); i > 0; i--)
			if (is_edge(channel, i)) {
				edge = i;
				return true;
			}
		return false;
	}

	Logic owner;
	shared_ptr<LogicSegment> segment;
	vector<uint16_t> data;
};

const vector<uint64_t> Positions = {0, 1, 2, 3, 4, 15, 16, 17, 999, 1000,
	1001, 4095, 4096, 4097, 65535, 65536, 69999, 70000, 70001, 123455, 123456,
	123457, 123459, 123460, 123461, 200000, 299990, 299998, 299999};

}

BOOST_FIXTURE_TEST_SUITE(LogicAnalysisTest, Fixture)

BOOST_AUTO_TEST_CASE(NextEdge)
{
	for (const int channel : {0, 1, 2, 3, 4, 9}) {
		for (const uint64_t from : Positions) {
			uint64_t expected = 0, actual = 0;
			const bool has_expected = brute_next(channel, from, expected);
			const bool has_actual = next_edge(*segment, channel, from, actual);

			BOOST_REQUIRE_EQUAL(has_actual, has_expected);
			if (has_expected)
				BOOST_REQUIRE_EQUAL(actual, expected);
		}
	}
}

BOOST_AUTO_TEST_CASE(PreviousEdge)
{
	for (const int channel : {0, 1, 2, 3, 4, 9}) {
		for (const uint64_t from : Positions) {
			uint64_t expected = 0, actual = 0;
			const bool has_expected = brute_previous(channel, from, expected);
			const bool has_actual = previous_edge(*segment, channel, from, actual);

			BOOST_REQUIRE_EQUAL(has_actual, has_expected);
			if (has_expected)
				BOOST_REQUIRE_EQUAL(actual, expected);
		}
	}
}

BOOST_AUTO_TEST_CASE(ConstantSignal)
{
	uint64_t edge = 0;

	BOOST_CHECK(!next_edge(*segment, 7, 0, edge));
	BOOST_CHECK(!next_edge(*segment, 7, 150000, edge));
	BOOST_CHECK(!previous_edge(*segment, 7, Total - 1, edge));
	BOOST_CHECK(!previous_edge(*segment, 7, 0, edge));
	BOOST_CHECK(!measure_pulse(*segment, 7, 1000).valid);

	const EdgeCount count = count_edges(*segment, 7, 0, Total - 1);
	BOOST_CHECK_EQUAL(count.rising, 0u);
	BOOST_CHECK_EQUAL(count.falling, 0u);
}

BOOST_AUTO_TEST_CASE(EdgeTypes)
{
	uint64_t edge = 0;

	BOOST_REQUIRE(next_edge_of_type(*segment, 1, EdgeType::Rising, 0, edge));
	BOOST_CHECK_EQUAL(edge, 1000u);
	BOOST_REQUIRE(next_edge_of_type(*segment, 1, EdgeType::Falling, 0, edge));
	BOOST_CHECK_EQUAL(edge, 2000u);
	BOOST_REQUIRE(next_edge_of_type(*segment, 1, EdgeType::Either, 1000, edge));
	BOOST_CHECK_EQUAL(edge, 2000u);
	BOOST_REQUIRE(next_edge_of_type(*segment, 3, EdgeType::Falling, 0, edge));
	BOOST_CHECK_EQUAL(edge, 123460u);
	BOOST_CHECK(!next_edge_of_type(*segment, 3, EdgeType::Rising, 123456, edge));
}

BOOST_AUTO_TEST_CASE(PulseMeasurementValues)
{
	const double samplerate = 1000000;

	PulseMeasurement m = measure_pulse(*segment, 4, 5001);
	BOOST_REQUIRE(m.valid);
	BOOST_REQUIRE(m.has_period);
	BOOST_CHECK_EQUAL(m.pulse_start, 5000u);
	BOOST_CHECK_EQUAL(m.pulse_end, 5003u);
	BOOST_CHECK_EQUAL(m.period_end, 5010u);
	BOOST_CHECK_EQUAL(m.width_samples(), 3u);
	BOOST_CHECK_EQUAL(m.period_samples(), 10u);
	BOOST_CHECK_CLOSE(m.width(samplerate), 3e-6, 1e-9);
	BOOST_CHECK_CLOSE(m.period(samplerate), 10e-6, 1e-9);
	BOOST_CHECK_CLOSE(m.frequency(samplerate), 100000.0, 1e-9);
	BOOST_CHECK_CLOSE(m.duty_cycle(), 30.0, 1e-9);

	m = measure_pulse(*segment, 4, 5000);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.pulse_start, 5000u);
	BOOST_CHECK_EQUAL(m.pulse_end, 5003u);

	m = measure_pulse(*segment, 4, 5005);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.pulse_start, 5003u);
	BOOST_CHECK_EQUAL(m.pulse_end, 5010u);
	BOOST_CHECK_EQUAL(m.period_end, 5013u);
	BOOST_CHECK_CLOSE(m.duty_cycle(), 70.0, 1e-9);

	m = measure_pulse(*segment, 1, 500);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.pulse_start, 0u);
	BOOST_CHECK_EQUAL(m.pulse_end, 1000u);
	BOOST_CHECK_EQUAL(m.period_end, 2000u);

	m = measure_pulse(*segment, 3, 200000);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK(!m.has_period);
	BOOST_CHECK_EQUAL(m.pulse_start, 123460u);
	BOOST_CHECK_EQUAL(m.pulse_end, Total);

	m = measure_pulse(*segment, 3, 123457);
	BOOST_REQUIRE(m.valid);
	BOOST_REQUIRE(m.has_period);
	BOOST_CHECK_EQUAL(m.width_samples(), 4u);
	BOOST_CHECK_EQUAL(m.period_end, Total);

	BOOST_CHECK(!measure_pulse(*segment, 4, Total).valid);
	BOOST_CHECK(!measure_pulse(*segment, 4, Total + 100).valid);
}

BOOST_AUTO_TEST_CASE(RangeMetricsOfChannels)
{
	RangeMetrics m = range_metrics(*segment, 1, 0, 100000, 1000000);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.edges.rising, 50u);
	BOOST_CHECK_EQUAL(m.edges.falling, 50u);
	BOOST_REQUIRE(m.has_frequency);
	BOOST_CHECK_CLOSE(m.frequency, 500.0, 1e-9);
	BOOST_CHECK_CLOSE(m.duty_cycle, 0.5, 1e-9);
	BOOST_CHECK_EQUAL(m.min_high, 1000u);
	BOOST_CHECK_EQUAL(m.max_high, 1000u);
	BOOST_CHECK_EQUAL(m.min_low, 1000u);
	BOOST_CHECK_EQUAL(m.max_low, 1000u);

	m = range_metrics(*segment, 4, 20000, 220000, 1000000);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.edges.rising, 20000u);
	BOOST_CHECK_CLOSE(m.frequency, 100000.0, 1e-9);
	BOOST_CHECK_CLOSE(m.duty_cycle, 0.3, 1e-3);
	BOOST_CHECK_EQUAL(m.min_high, 3u);
	BOOST_CHECK_EQUAL(m.max_high, 3u);
	BOOST_CHECK_EQUAL(m.min_low, 7u);
	BOOST_CHECK_EQUAL(m.max_low, 7u);

	m = range_metrics(*segment, 3, 123000, 124000, 1000000);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.edges.rising, 1u);
	BOOST_CHECK_EQUAL(m.edges.falling, 1u);
	BOOST_CHECK(!m.has_frequency);
	BOOST_CHECK_CLOSE(m.duty_cycle, 0.004, 1e-6);
	BOOST_CHECK_EQUAL(m.min_high, 4u);
	BOOST_CHECK_EQUAL(m.max_high, 4u);
	BOOST_CHECK_EQUAL(m.min_low, 0u);

	m = range_metrics(*segment, 2, 1000, 2000, 1000000);
	BOOST_REQUIRE(m.valid);
	BOOST_CHECK_EQUAL(m.edges.rising + m.edges.falling, 0u);
	BOOST_CHECK_EQUAL(m.duty_cycle, 0.0);

	BOOST_CHECK(!range_metrics(*segment, 1, 5000, 5000, 1000000).valid);
	BOOST_CHECK(!range_metrics(*segment, 1, Total + 5, Total + 50, 1000000).valid);
}

BOOST_AUTO_TEST_CASE(EdgeCounts)
{
	const vector< std::pair<uint64_t, uint64_t> > ranges = {{0, Total - 1},
		{0, 0}, {5, 6}, {2, 3}, {999, 1000}, {1000, 1001}, {12345, 234567},
		{123456, 123460}, {123455, 123459}, {299000, 299999},
		{0, 10000000}};

	for (const int channel : {0, 1, 2, 3, 4, 9}) {
		for (const auto &range : ranges) {
			uint64_t rising = 0, falling = 0;
			const uint64_t end = std::min(range.second, Total - 1);
			for (uint64_t i = range.first + 1; i <= end; i++) {
				if (!is_edge(channel, i))
					continue;
				if (level(channel, i))
					rising++;
				else
					falling++;
			}

			const EdgeCount count =
				count_edges(*segment, channel, range.first, range.second);
			BOOST_REQUIRE_EQUAL(count.rising, rising);
			BOOST_REQUIRE_EQUAL(count.falling, falling);
		}
	}
}

BOOST_AUTO_TEST_CASE(EdgeDistances)
{
	EdgeDistance d = edge_distance(*segment, 1, EdgeType::Rising,
		2, EdgeType::Rising, 0);
	BOOST_REQUIRE(d.valid);
	BOOST_CHECK_EQUAL(d.first_edge, 1000u);
	BOOST_CHECK_EQUAL(d.second_edge, 70000u);

	d = edge_distance(*segment, 2, EdgeType::Either, 1, EdgeType::Falling, 0);
	BOOST_REQUIRE(d.valid);
	BOOST_CHECK_EQUAL(d.first_edge, 70000u);
	BOOST_CHECK_EQUAL(d.second_edge, 72000u);

	d = edge_distance(*segment, 3, EdgeType::Rising, 3, EdgeType::Falling, 0);
	BOOST_REQUIRE(d.valid);
	BOOST_CHECK_EQUAL(d.second_edge - d.first_edge, 4u);

	d = edge_distance(*segment, 3, EdgeType::Falling, 3, EdgeType::Rising, 0);
	BOOST_CHECK(!d.valid);

	d = edge_distance(*segment, 7, EdgeType::Either, 1, EdgeType::Either, 0);
	BOOST_CHECK(!d.valid);
}

BOOST_AUTO_TEST_CASE(PatternSearch)
{
	const vector<Pattern> patterns = {
		{{1, PatternCondition::High}},
		{{1, PatternCondition::Low}, {2, PatternCondition::High}},
		{{3, PatternCondition::Rising}},
		{{3, PatternCondition::Falling}},
		{{1, PatternCondition::Either}},
		{{0, PatternCondition::Rising}, {1, PatternCondition::High},
			{2, PatternCondition::High}},
		{{1, PatternCondition::Rising}, {9, PatternCondition::Low}},
		{{2, PatternCondition::Either}, {9, PatternCondition::High}},
		{{0, PatternCondition::DontCare}, {9, PatternCondition::Rising}},
		{{1, PatternCondition::Rising}, {2, PatternCondition::Falling}},
		{{7, PatternCondition::High}},
		{{7, PatternCondition::Either}},
	};

	const auto brute_match = [&](const Pattern &pattern, uint64_t i) {
		for (const auto &entry : pattern) {
			const int ch = entry.first;
			switch (entry.second) {
			case PatternCondition::Low:
				if (level(ch, i)) return false;
				break;
			case PatternCondition::High:
				if (!level(ch, i)) return false;
				break;
			case PatternCondition::Rising:
				if (!is_edge(ch, i) || !level(ch, i)) return false;
				break;
			case PatternCondition::Falling:
				if (!is_edge(ch, i) || level(ch, i)) return false;
				break;
			case PatternCondition::Either:
				if (!is_edge(ch, i)) return false;
				break;
			case PatternCondition::DontCare:
				break;
			}
		}
		return true;
	};

	for (const Pattern &pattern : patterns) {
		for (const uint64_t from : Positions) {
			bool has_expected = false;
			uint64_t expected = 0, actual = 0;

			for (uint64_t i = from + 1; i < Total && !has_expected; i++)
				if (brute_match(pattern, i)) {
					expected = i;
					has_expected = true;
				}

			bool has_actual = search_pattern(*segment, pattern, from, true, actual);
			BOOST_REQUIRE_EQUAL(has_actual, has_expected);
			if (has_expected)
				BOOST_REQUIRE_EQUAL(actual, expected);

			has_expected = false;
			for (uint64_t i = from; i > 0 && !has_expected; i--)
				if (brute_match(pattern, i - 1)) {
					expected = i - 1;
					has_expected = true;
				}

			has_actual = search_pattern(*segment, pattern, from, false, actual);
			BOOST_REQUIRE_EQUAL(has_actual, has_expected);
			if (has_expected)
				BOOST_REQUIRE_EQUAL(actual, expected);
		}
	}

	uint64_t match = 0;
	BOOST_CHECK(!search_pattern(*segment, Pattern(), 0, true, match));
	BOOST_CHECK(!search_pattern(*segment,
		{{0, PatternCondition::DontCare}}, 0, true, match));
}

BOOST_AUTO_TEST_CASE(EdgeLists)
{
	for (int channel : {0, 1, 2, 3, 7, 9}) {
		const EdgeList list = edge_list(*segment, channel, 0, Total, 1000000);
		BOOST_REQUIRE(list.valid);
		BOOST_CHECK(!list.truncated);
		BOOST_CHECK_EQUAL(list.initial_level, level(channel, 0));
		vector<uint64_t> expected;
		for (uint64_t i = 1; i < Total; i++)
			if (is_edge(channel, i))
				expected.push_back(i);
		BOOST_CHECK_MESSAGE(list.edges == expected, "channel " << channel <<
			" sizes " << list.edges.size() << " " << expected.size() << " last " <<
			(list.edges.empty() ? 0 : list.edges.back()) << " " <<
			(expected.empty() ? 0 : expected.back()));
	}

	// A range, and a limit that cuts it back.
	const EdgeList part = edge_list(*segment, 1, 1000, 100000, 1000000);
	for (const uint64_t edge : part.edges)
		BOOST_CHECK(edge > 1000 && edge < 100000);
	const EdgeList few = edge_list(*segment, 1, 0, Total, 3);
	BOOST_CHECK(few.truncated);
	BOOST_REQUIRE_EQUAL(few.edges.size(), 3u);
	BOOST_CHECK_EQUAL(few.end, few.edges.back() + 1);
}

BOOST_AUTO_TEST_CASE(PatternStartsMatchBruteForce)
{
	const vector<Pattern> patterns = {
		{{1, PatternCondition::High}},
		{{1, PatternCondition::Low}, {2, PatternCondition::High}},
		{{3, PatternCondition::Rising}},
		{{1, PatternCondition::Either}},
		{{1, PatternCondition::Rising}, {9, PatternCondition::Low}},
		{{7, PatternCondition::High}},
	};

	const auto holds = [&](const Pattern &pattern, uint64_t i) {
		for (const auto &entry : pattern) {
			const int ch = entry.first;
			switch (entry.second) {
			case PatternCondition::Low: if (level(ch, i)) return false; break;
			case PatternCondition::High: if (!level(ch, i)) return false; break;
			case PatternCondition::Rising:
				if (!is_edge(ch, i) || !level(ch, i)) return false; break;
			case PatternCondition::Falling:
				if (!is_edge(ch, i) || level(ch, i)) return false; break;
			case PatternCondition::Either: if (!is_edge(ch, i)) return false; break;
			case PatternCondition::DontCare: break;
			}
		}
		return true;
	};
	const auto has_edges = [](const Pattern &pattern) {
		for (const auto &entry : pattern)
			if ((entry.second == PatternCondition::Rising) ||
				(entry.second == PatternCondition::Falling) ||
				(entry.second == PatternCondition::Either))
				return true;
		return false;
	};

	for (const Pattern &pattern : patterns)
		for (const std::pair<uint64_t, uint64_t> &range :
			vector<std::pair<uint64_t, uint64_t>>({{0, Total}, {70000, 123457},
				{1001, 4097}})) {
			const bool edges = has_edges(pattern);
			uint64_t total = 0;
			vector<uint64_t> expected;
			const uint64_t first = std::max<uint64_t>(range.first, edges ? 1 : 0);
			for (uint64_t i = first; i < range.second; i++) {
				const bool before = (i > 0) && (edges ? ((i > first) &&
					holds(pattern, i - 1)) : holds(pattern, i - 1));
				if (holds(pattern, i) && !before) {
					total++;
					if (expected.size() < 50)
						expected.push_back(i);
				}
			}
			const PatternStarts found = find_pattern_starts(*segment, pattern,
				range.first, range.second, 50);
			BOOST_CHECK_EQUAL(found.total, total);
			BOOST_CHECK(found.starts == expected);
		}

	BOOST_CHECK_EQUAL(find_pattern_starts(*segment, Pattern(), 0, Total, 10).total, 0u);
}

BOOST_AUTO_TEST_CASE(BoundedSegment)
{
	const uint64_t capacity = 50000;

	Logic bounded_owner(16);
	const auto bounded =
		make_shared<LogicSegment>(bounded_owner, 0, 2, 1000000, capacity);
	for (uint64_t i = 0; i < Total; i += 7777) {
		const uint64_t count = std::min((uint64_t)7777, Total - i);
		bounded->append_payload(data.data() + i, count * 2);
	}

	const uint64_t first = bounded->first_sample();
	BOOST_REQUIRE_EQUAL(first, Total - capacity);

	uint64_t edge = 0, expected = 0;

	BOOST_REQUIRE(next_edge(*bounded, 1, 0, edge));
	BOOST_REQUIRE(brute_next(1, first, expected));
	BOOST_CHECK_EQUAL(edge, expected);

	BOOST_CHECK(!previous_edge(*bounded, 1, first, edge));
	BOOST_REQUIRE(previous_edge(*bounded, 2, Total - 1, edge));
	BOOST_CHECK_EQUAL(edge, 280000u);
	BOOST_CHECK(!previous_edge(*bounded, 2, 279999, edge));

	BOOST_REQUIRE(previous_edge(*bounded, 1, Total - 1, edge));
	BOOST_REQUIRE(brute_previous(1, Total - 1, expected));
	BOOST_CHECK_EQUAL(edge, expected);

	BOOST_CHECK(!measure_pulse(*bounded, 1, 100).valid);

	const EdgeCount count = count_edges(*bounded, 1, 0, Total - 1);
	uint64_t edges = 0;
	for (uint64_t i = first + 1; i < Total; i++)
		if (is_edge(1, i))
			edges++;
	BOOST_CHECK_EQUAL(count.rising + count.falling, edges);

	uint64_t match = 0;
	BOOST_REQUIRE(search_pattern(*bounded, {{1, PatternCondition::Rising}},
		0, true, match));
	BOOST_CHECK_GT(match, first);
	BOOST_CHECK(is_edge(1, match) && level(1, match));
	BOOST_CHECK(!search_pattern(*bounded, {{1, PatternCondition::Rising}},
		first + 1, false, match));
}

BOOST_AUTO_TEST_SUITE_END()
