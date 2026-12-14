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
#include <map>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <pv/data/glitchfilter.hpp>
#include <pv/data/softtrigger.hpp>
#ifdef ENABLE_DECODE
#include <pv/data/decode/valueformat.hpp>
#endif
#include <pv/data/terminaltext.hpp>

using std::map;
using std::vector;

using pv::data::AnnotationEvent;
using pv::data::GlitchFilter;
using pv::data::PulseTrigger;
using pv::data::PulseTriggerEvaluator;

namespace {

vector<uint8_t> levels(const vector< std::pair<uint8_t, size_t> > &runs)
{
	vector<uint8_t> samples;
	for (const auto &run : runs)
		samples.insert(samples.end(), run.second, run.first);
	return samples;
}

vector<uint8_t> filter_in_blocks(GlitchFilter &filter,
	const vector<uint8_t> &input, const vector<size_t> &block_sizes)
{
	vector<uint8_t> output;
	size_t position = 0;
	size_t block = 0;

	while (position < input.size()) {
		const size_t count = std::min(block_sizes[block % block_sizes.size()],
			input.size() - position);
		filter.process(input.data() + position, count, output);
		position += count;
		block++;
	}
	filter.flush(output);

	return output;
}

bool feed_in_blocks(PulseTriggerEvaluator &evaluator,
	const vector<uint8_t> &input, size_t block_size, uint64_t &trigger_sample)
{
	for (size_t position = 0; position < input.size(); position += block_size) {
		const size_t count = std::min(block_size, input.size() - position);
		if (evaluator.feed(input.data() + position, count, 1, position,
			trigger_sample))
			return true;
	}
	return false;
}

}

BOOST_AUTO_TEST_SUITE(SoftCaptureTest)

BOOST_AUTO_TEST_CASE(GlitchFilterWidths)
{
	const vector<uint8_t> input = levels({{0, 20}, {1, 3}, {0, 20}, {1, 4},
		{0, 20}, {1, 9}, {0, 2}, {1, 10}, {0, 5}});
	const vector<uint8_t> expected = levels({{0, 20}, {0, 3}, {0, 20}, {1, 4},
		{0, 20}, {1, 9}, {1, 2}, {1, 10}, {0, 5}});

	for (const vector<size_t> &blocks : vector< vector<size_t> >{
		{1000}, {1}, {7}, {21}, {22}, {3, 5, 11, 2}}) {
		GlitchFilter filter(1, {{0, 4}});
		BOOST_CHECK(filter.active());
		BOOST_CHECK(filter_in_blocks(filter, input, blocks) == expected);
	}
}

BOOST_AUTO_TEST_CASE(GlitchFilterSplitAcrossBlocks)
{
	const vector<uint8_t> input = levels({{0, 10}, {1, 3}, {0, 10}, {1, 6}, {0, 4}});
	const vector<uint8_t> expected = levels({{0, 23}, {1, 6}, {0, 4}});

	GlitchFilter filter(1, {{0, 5}});
	vector<uint8_t> output;

	filter.process(input.data(), 12, output);
	BOOST_CHECK_EQUAL(output.size(), 10u);
	filter.process(input.data() + 12, 13, output);
	BOOST_CHECK_EQUAL(output.size(), 23u);
	filter.process(input.data() + 25, input.size() - 25, output);
	filter.flush(output);

	BOOST_CHECK(output == expected);
}

BOOST_AUTO_TEST_CASE(GlitchFilterOtherChannelsUntouched)
{
	vector<uint8_t> input;
	for (size_t i = 0; i < 400; i++) {
		const uint8_t d0 = ((i >= 100) && (i < 102)) ? 1 : 0;
		const uint8_t d1 = (i % 2) ? 2 : 0;
		const uint8_t d9 = ((i >= 200) && (i < 203)) ? 2 : 0;
		input.push_back(d0 | d1);
		input.push_back(d9);
	}

	GlitchFilter filter(2, {{0, 3}, {9, 3}});
	vector<uint8_t> output;
	for (size_t position = 0; position < 400; position += 50)
		filter.process(input.data() + position * 2, 50, output);
	filter.flush(output);

	BOOST_REQUIRE_EQUAL(output.size(), input.size());
	for (size_t i = 0; i < 400; i++) {
		BOOST_CHECK_EQUAL(output[i * 2] & 1, 0);
		BOOST_CHECK_EQUAL(output[i * 2] & 2, input[i * 2] & 2);
		BOOST_CHECK_EQUAL(output[i * 2 + 1], input[i * 2 + 1]);
	}

	GlitchFilter inactive(1, {{0, 1}, {3, 0}, {12, 5}});
	BOOST_CHECK(!inactive.active());
}

BOOST_AUTO_TEST_CASE(PulseTriggerWidths)
{
	const vector<uint8_t> input = levels({{0, 10}, {1, 3}, {0, 10}, {1, 8},
		{0, 10}, {1, 20}, {0, 10}});

	struct Case {
		bool high;
		uint64_t min, max;
		bool expected;
		uint64_t sample;
	};

	const vector<Case> cases = {
		{true, 0, 0, true, 13},
		{true, 5, 0, true, 31},
		{true, 0, 2, false, 0},
		{true, 0, 3, true, 13},
		{true, 4, 10, true, 31},
		{true, 9, 30, true, 61},
		{true, 21, 0, false, 0},
		{false, 0, 0, true, 23},
		{false, 11, 0, false, 0},
		{false, 10, 10, true, 23}
	};

	for (const Case &c : cases)
		for (const size_t block : {1000u, 1u, 7u}) {
			PulseTrigger trigger;
			trigger.channel = 0;
			trigger.high = c.high;
			trigger.min_samples = c.min;
			trigger.max_samples = c.max;

			PulseTriggerEvaluator evaluator(trigger);
			uint64_t sample = 0;
			BOOST_CHECK_EQUAL(feed_in_blocks(evaluator, input, block, sample),
				c.expected);
			if (c.expected)
				BOOST_CHECK_EQUAL(sample, c.sample);
		}
}

BOOST_AUTO_TEST_CASE(PulseTriggerLinkedChannels)
{
	vector<uint8_t> input;
	for (size_t i = 0; i < 100; i++) {
		const bool pulse = ((i >= 10) && (i < 15)) || ((i >= 30) && (i < 35)) ||
			((i >= 60) && (i < 65));
		const bool d1 = (i >= 28) && (i < 33);
		const bool d2 = (i >= 50);
		input.push_back((pulse ? 1 : 0) | (d1 ? 2 : 0) | (d2 ? 4 : 0));
	}

	PulseTrigger trigger;
	trigger.channel = 0;
	trigger.high = true;
	uint64_t sample = 0;

	trigger.linked = {{1, false}};
	{
		PulseTriggerEvaluator evaluator(trigger);
		BOOST_REQUIRE(feed_in_blocks(evaluator, input, 9, sample));
		BOOST_CHECK_EQUAL(sample, 15u);
	}

	trigger.linked = {{1, true}};
	{
		PulseTriggerEvaluator evaluator(trigger);
		BOOST_CHECK(!feed_in_blocks(evaluator, input, 9, sample));
	}

	trigger.linked = {{1, false}, {2, true}};
	{
		PulseTriggerEvaluator evaluator(trigger);
		BOOST_REQUIRE(feed_in_blocks(evaluator, input, 9, sample));
		BOOST_CHECK_EQUAL(sample, 65u);
	}
}

BOOST_AUTO_TEST_CASE(PulseTriggerNeedsAnEdge)
{
	const vector<uint8_t> input = levels({{1, 10}, {0, 10}});

	PulseTrigger trigger;
	PulseTriggerEvaluator evaluator(trigger);
	uint64_t sample = 0;
	BOOST_CHECK(!feed_in_blocks(evaluator, input, 4, sample));
}

BOOST_AUTO_TEST_CASE(ProtocolTriggerMatching)
{
	const vector<AnnotationEvent> annotations = {
		{100, "Start"}, {900, "Address write: 62"}, {300, "Address write: 62"},
		{500, "Data write: 0F"}};
	uint64_t sample = 0;

	BOOST_REQUIRE(pv::data::find_protocol_trigger(annotations, "address WRITE",
		0, sample));
	BOOST_CHECK_EQUAL(sample, 300u);

	BOOST_REQUIRE(pv::data::find_protocol_trigger(annotations, "62", 301, sample));
	BOOST_CHECK_EQUAL(sample, 900u);

	BOOST_CHECK(!pv::data::find_protocol_trigger(annotations, "62", 901, sample));
	BOOST_CHECK(!pv::data::find_protocol_trigger(annotations, "Stop", 0, sample));
	BOOST_CHECK(!pv::data::find_protocol_trigger(annotations, "", 0, sample));
}

BOOST_AUTO_TEST_CASE(TerminalText)
{
	using pv::data::TerminalEvent;
	using pv::data::render_terminal_text;

	BOOST_CHECK_EQUAL(render_terminal_text({
		{300, {'c'}}, {100, {'a'}}, {200, {'b'}}, {200, {'B'}}}), "abBc");

	BOOST_CHECK_EQUAL(render_terminal_text({
		{1, {'o', 'n', 'e', '\r', '\n', 't', 'w', 'o', '\n', '3', '\r', '4'}}}),
		"one\ntwo\n3\n4");

	BOOST_CHECK_EQUAL(render_terminal_text({{1, {'a', '\r'}}, {2, {'\n', 'b'}}}),
		"a\nb");
	// The second CR is at the start of a line and adds nothing, as on a
	// terminal.
	BOOST_CHECK_EQUAL(render_terminal_text({{1, {'\r', '\r', '\n', '\n'}}}),
		"\n\n");

	BOOST_CHECK_EQUAL(render_terminal_text({
		{1, {0x00, 'A', 0x7f, 0xff, '\t', 0x1b, ' ', '~'}}}),
		"\\x00A\\x7F\\xFF\t\\x1B ~");

	BOOST_CHECK(render_terminal_text({}).empty());
}

#ifdef ENABLE_DECODE
BOOST_AUTO_TEST_CASE(DecoderValueFormat)
{
	using pv::data::decode::ValueFormat;
	using pv::data::decode::format_value_text;

	BOOST_CHECK(format_value_text("4B", ValueFormat::Original) == "4B");
	BOOST_CHECK(format_value_text("4B", ValueFormat::Hexadecimal) == "0x4B");
	BOOST_CHECK(format_value_text("4B", ValueFormat::Decimal) == "75");
	BOOST_CHECK(format_value_text("4B", ValueFormat::Octal) == "0o113");
	BOOST_CHECK(format_value_text("4B", ValueFormat::Binary) == "0b01001011");
	BOOST_CHECK(format_value_text("4B", ValueFormat::Ascii) == "'K'");
	BOOST_CHECK(format_value_text("00", ValueFormat::Ascii) == "'.'");
	BOOST_CHECK(format_value_text("Data write: 0x4E", ValueFormat::Decimal) ==
		"Data write: 78");
	BOOST_CHECK(format_value_text("Address read: 50", ValueFormat::Binary) ==
		"Address read: 0b01010000");
	BOOST_CHECK(format_value_text("48656C6C", ValueFormat::Ascii) == "'Hell'");
	BOOST_CHECK(format_value_text("CRC=FFFF", ValueFormat::Decimal) == "CRC=65535");

	for (const char *const unchanged : {"ACK", "Start", "4", "4b", "ABC", "Stop bit",
		"12345678901234567890", "", "Read", "x4B"})
		BOOST_CHECK(format_value_text(unchanged, ValueFormat::Decimal) == unchanged);
}
#endif

BOOST_AUTO_TEST_SUITE_END()
