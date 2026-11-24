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

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <pv/data/analog.hpp>
#include <pv/data/analogsegment.hpp>
#include <pv/data/logic.hpp>
#include <pv/data/logicsegment.hpp>

using pv::data::Analog;
using pv::data::AnalogSegment;
using pv::data::DiscardedSamples;
using pv::data::Logic;
using pv::data::LogicSegment;

using std::atomic;
using std::make_shared;
using std::min;
using std::shared_ptr;
using std::vector;

static uint64_t logic_value(uint64_t i)
{
	uint64_t value = 0;

	if (((i / 7) & 1) && ((i / 50000) % 3 == 0))
		value |= 1;
	if ((i / 100000) & 1)
		value |= 2;
	if ((i / 3000) & 1)
		value |= 4;
	if ((i % 65537) == 0)
		value |= 8;
	value |= ((i >> 4) & 0xf) << 4;
	value |= ((i / 1000) & 0xffff) << 8;

	return value;
}

static float analog_value(uint64_t i)
{
	return (float)((i * 7919) % 1000) - 500.0f + (float)(i / 100000);
}

static void append_logic(const shared_ptr<LogicSegment> &segment,
	unsigned int unit_size, uint64_t start, uint64_t count)
{
	vector<uint8_t> data(count * unit_size);

	for (uint64_t i = 0; i < count; i++) {
		const uint64_t value = logic_value(start + i);
		memcpy(data.data() + i * unit_size, &value, unit_size);
	}

	segment->append_payload(data.data(), data.size());
}

static void fill_logic(const shared_ptr<LogicSegment> &segment,
	unsigned int unit_size, uint64_t total, uint64_t block)
{
	for (uint64_t i = 0; i < total; i += block)
		append_logic(segment, unit_size, i, min(block, total - i));
}

static void check_logic_content(const shared_ptr<LogicSegment> &segment,
	unsigned int unit_size, uint64_t start, uint64_t end)
{
	vector<uint8_t> data((end - start) * unit_size);
	segment->get_samples(start, end, data.data());

	for (uint64_t i = start; i < end; i++) {
		uint64_t stored = 0;
		memcpy(&stored, data.data() + (i - start) * unit_size, unit_size);

		uint64_t expected = 0;
		const uint64_t value = logic_value(i);
		memcpy(&expected, &value, unit_size);

		BOOST_REQUIRE_EQUAL(stored, expected);
	}
}

static void fill_analog(const shared_ptr<AnalogSegment> &segment,
	uint64_t total, uint64_t block)
{
	vector<float> data(block);

	for (uint64_t i = 0; i < total; i += block) {
		const uint64_t count = min(block, total - i);
		for (uint64_t n = 0; n < count; n++)
			data[n] = analog_value(i + n);
		segment->append_interleaved_samples(data.data(), count, 1);
	}
}

BOOST_AUTO_TEST_SUITE(BoundedSegmentTest)

BOOST_AUTO_TEST_CASE(UnboundedUnchanged)
{
	Logic owner(8);
	const auto segment = make_shared<LogicSegment>(owner, 0, 1, 1000000);

	fill_logic(segment, 1, 200000, 3333);

	BOOST_CHECK_EQUAL(segment->capacity(), 0u);
	BOOST_CHECK_EQUAL(segment->first_sample(), 0u);
	BOOST_CHECK_EQUAL(segment->get_sample_count(), 200000u);
	check_logic_content(segment, 1, 0, 200000);
}

BOOST_AUTO_TEST_CASE(MinimumCapacity)
{
	Logic owner(8);
	const auto segment = make_shared<LogicSegment>(owner, 0, 1, 1000000, 10);

	BOOST_CHECK_EQUAL(segment->capacity(), 1024u);
}

BOOST_AUTO_TEST_CASE(UpToCapacity)
{
	Logic owner(8);
	const auto bounded = make_shared<LogicSegment>(owner, 0, 1, 1000000, 4096);
	const auto unbounded = make_shared<LogicSegment>(owner, 1, 1, 1000000);

	fill_logic(bounded, 1, 4096, 500);
	fill_logic(unbounded, 1, 4096, 500);

	BOOST_CHECK_EQUAL(bounded->get_sample_count(), 4096u);
	BOOST_CHECK_EQUAL(bounded->first_sample(), 0u);

	vector<uint8_t> a(4096), b(4096);
	bounded->get_samples(0, 4096, a.data());
	unbounded->get_samples(0, 4096, b.data());
	BOOST_CHECK(a == b);
}

BOOST_AUTO_TEST_CASE(BeyondCapacity)
{
	const uint64_t capacity = 4096;
	const uint64_t total = 50000;

	for (const uint64_t block : {(uint64_t)100, capacity, (uint64_t)10000,
		total}) {
		Logic owner(8);
		const auto segment =
			make_shared<LogicSegment>(owner, 0, 1, 1000000, capacity);

		fill_logic(segment, 1, total, block);

		BOOST_CHECK_EQUAL(segment->get_sample_count(), total);
		BOOST_CHECK_EQUAL(segment->first_sample(), total - capacity);

		check_logic_content(segment, 1, total - capacity, total);
		check_logic_content(segment, 1, total - 10, total);

		vector<uint8_t> data(capacity + 1);
		BOOST_CHECK_THROW(segment->get_samples(total - capacity - 1, total,
			data.data()), DiscardedSamples);
		BOOST_CHECK_THROW(segment->get_samples(0, 10, data.data()),
			DiscardedSamples);
	}
}

BOOST_AUTO_TEST_CASE(UnitSizes)
{
	const uint64_t capacity = 8192;
	const uint64_t total = 100000;

	for (const unsigned int unit_size : {2u, 3u, 4u, 8u}) {
		Logic owner(unit_size * 8);
		const auto segment =
			make_shared<LogicSegment>(owner, 0, unit_size, 1000000, capacity);

		fill_logic(segment, unit_size, total, 777);

		BOOST_CHECK_EQUAL(segment->first_sample(), total - capacity);
		check_logic_content(segment, unit_size, total - capacity, total);
	}
}

BOOST_AUTO_TEST_CASE(MemoryBound)
{
	const uint64_t capacity = 65536;
	const uint64_t total = 5000000;

	Logic owner(8);
	const auto segment =
		make_shared<LogicSegment>(owner, 0, 1, 1000000, capacity);

	uint64_t max_chunks = 0, max_level0 = 0;
	for (uint64_t i = 0; i < total; i += 10007) {
		append_logic(segment, 1, i, min((uint64_t)10007, total - i));

		max_chunks = std::max(max_chunks, (uint64_t)segment->data_chunks_.size());
		max_level0 = std::max(max_level0,
			segment->mip_map_[0].length - segment->mip_map_[0].offset);
	}

	const uint64_t samples_per_chunk = segment->chunk_size_ / segment->unit_size_;
	BOOST_CHECK_LE(max_chunks * samples_per_chunk,
		capacity + 2 * samples_per_chunk);
	BOOST_CHECK_LE(max_level0, 2 * (capacity / 16) + 16);

	for (unsigned int level = 1; level < LogicSegment::ScaleStepCount; level++) {
		const auto &m = segment->mip_map_[level];
		BOOST_CHECK_LE(m.length - m.offset,
			2 * (capacity >> ((level + 1) * 4)) + 64);
	}

	check_logic_content(segment, 1, total - capacity, total);

	Analog analog_owner;
	const auto analog =
		make_shared<AnalogSegment>(analog_owner, 0, 1000000, capacity);

	fill_analog(analog, total, 10007);

	const uint64_t analog_samples_per_chunk =
		analog->chunk_size_ / analog->unit_size_;
	BOOST_CHECK_LE(analog->data_chunks_.size() * analog_samples_per_chunk,
		capacity + 2 * analog_samples_per_chunk);
	BOOST_CHECK_LE(analog->envelope_levels_[0].length -
		analog->envelope_levels_[0].offset, 2 * (capacity / 16) + 16);
}

BOOST_AUTO_TEST_CASE(EdgesMatchUnbounded)
{
	const uint64_t capacity = 300000;

	for (const uint64_t total : {(uint64_t)250000, (uint64_t)400000,
		(uint64_t)2500000}) {
		Logic owner(8);
		const auto bounded =
			make_shared<LogicSegment>(owner, 0, 1, 1000000, capacity);
		const auto unbounded = make_shared<LogicSegment>(owner, 1, 1, 1000000);

		fill_logic(bounded, 1, total, 4999);
		fill_logic(unbounded, 1, total, 4999);

		const uint64_t first = bounded->first_sample();
		const uint64_t end = total - 1;

		for (const int sig_index : {0, 1, 2, 3, 4}) {
			for (const float min_length : {1.0f, 4.0f, 20.0f, 300.0f,
				5000.0f, 70000.0f}) {
				vector<LogicSegment::EdgePair> expected, actual, clamped;

				unbounded->get_subsampled_edges(expected, first, end,
					min_length, sig_index);
				bounded->get_subsampled_edges(actual, first, end,
					min_length, sig_index);
				bounded->get_subsampled_edges(clamped, 0, end,
					min_length, sig_index);

				BOOST_REQUIRE(!expected.empty());
				BOOST_REQUIRE(actual == expected);
				BOOST_REQUIRE(clamped == expected);
			}
		}

		const uint64_t middle = first + (total - first) / 2;
		for (const int sig_index : {1, 2}) {
			vector<LogicSegment::EdgePair> expected, actual;

			unbounded->get_subsampled_edges(expected, middle, end, 1.0f,
				sig_index, true);
			bounded->get_subsampled_edges(actual, middle, end, 1.0f,
				sig_index, true);

			BOOST_CHECK(actual == expected);
		}
	}
}

BOOST_AUTO_TEST_CASE(SurroundingEdges)
{
	const uint64_t capacity = 300000;
	const uint64_t total = 1000000;

	Logic owner(8);
	const auto bounded =
		make_shared<LogicSegment>(owner, 0, 1, 1000000, capacity);

	fill_logic(bounded, 1, total, 4999);

	vector<LogicSegment::EdgePair> edges;
	bounded->get_surrounding_edges(edges, 850000, 1.0f, 1);
	BOOST_REQUIRE_EQUAL(edges.size(), 2u);
	BOOST_CHECK_EQUAL(edges[0].first, 800000);
	BOOST_CHECK_EQUAL(edges[1].first, 900000);

	edges.clear();
	bounded->get_surrounding_edges(edges, 100, 1.0f, 1);
	BOOST_CHECK(edges.empty());
}

BOOST_AUTO_TEST_CASE(AnalogContent)
{
	const uint64_t capacity = 4096;
	const uint64_t total = 50000;

	for (const uint64_t block : {(uint64_t)100, capacity, (uint64_t)10000}) {
		Analog owner;
		const auto segment =
			make_shared<AnalogSegment>(owner, 0, 1000000, capacity);

		fill_analog(segment, total, block);

		BOOST_CHECK_EQUAL(segment->get_sample_count(), total);
		BOOST_CHECK_EQUAL(segment->first_sample(), total - capacity);

		vector<float> data(capacity);
		segment->get_samples(total - capacity, total, data.data());
		for (uint64_t i = 0; i < capacity; i++)
			BOOST_REQUIRE_EQUAL(data[i], analog_value(total - capacity + i));

		BOOST_CHECK_EQUAL(segment->get_sample(total - 1),
			analog_value(total - 1));
		BOOST_CHECK_THROW(segment->get_sample(0), DiscardedSamples);
		BOOST_CHECK_THROW(segment->get_samples(0, 10, data.data()),
			DiscardedSamples);
	}
}

BOOST_AUTO_TEST_CASE(EnvelopeMatchesUnbounded)
{
	const uint64_t capacity = 300000;

	for (const uint64_t total : {(uint64_t)250000, (uint64_t)400000,
		(uint64_t)2500000}) {
		Analog owner;
		const auto bounded =
			make_shared<AnalogSegment>(owner, 0, 1000000, capacity);
		const auto unbounded = make_shared<AnalogSegment>(owner, 1, 1000000);

		fill_analog(bounded, total, 4999);
		fill_analog(unbounded, total, 4999);

		BOOST_CHECK(bounded->get_min_max() == unbounded->get_min_max());

		const uint64_t first = bounded->first_sample();

		for (const float min_length : {16.0f, 300.0f, 5000.0f, 70000.0f}) {
			AnalogSegment::EnvelopeSection probe, expected, actual;

			unbounded->get_envelope_section(probe, 0, total, min_length);
			const uint64_t block = probe.scale;
			delete[] probe.samples;

			const uint64_t start = (first + block - 1) / block * block;
			if (start >= total)
				continue;

			unbounded->get_envelope_section(expected, start, total, min_length);
			bounded->get_envelope_section(actual, 0, total, min_length);

			BOOST_REQUIRE_EQUAL(actual.start, expected.start);
			BOOST_REQUIRE_EQUAL(actual.scale, expected.scale);
			BOOST_REQUIRE_EQUAL(actual.length, expected.length);
			for (uint64_t i = 0; i < actual.length; i++) {
				BOOST_REQUIRE_EQUAL(actual.samples[i].min, expected.samples[i].min);
				BOOST_REQUIRE_EQUAL(actual.samples[i].max, expected.samples[i].max);
			}

			delete[] expected.samples;
			delete[] actual.samples;
		}
	}
}

BOOST_AUTO_TEST_CASE(ConcurrentReader)
{
	const uint64_t capacity = 20000;
	const uint64_t total = 3000000;

	Logic owner(8);
	const auto segment =
		make_shared<LogicSegment>(owner, 0, 1, 1000000, capacity);

	append_logic(segment, 1, 0, 1000);

	atomic<bool> done(false);
	atomic<uint64_t> mismatches(0), reads(0), discarded(0);

	std::thread reader([&]() {
		vector<uint8_t> data(512);
		vector<LogicSegment::EdgePair> edges;

		while (!done) {
			const uint64_t count = segment->get_sample_count();
			const uint64_t first = segment->first_sample();
			const uint64_t start =
				(count - first > 600) ? count - 600 : first;
			const uint64_t end = min(start + 512, count);

			try {
				segment->get_samples(start, end, data.data());
				for (uint64_t i = start; i < end; i++)
					if (data[i - start] != (uint8_t)logic_value(i))
						mismatches++;
				reads++;
			} catch (DiscardedSamples&) {
				discarded++;
			}

			edges.clear();
			segment->get_subsampled_edges(edges, first, count - 1, 50.0f, 2);
		}
	});

	for (uint64_t i = 1000; i < total; i += 1777)
		append_logic(segment, 1, i, min((uint64_t)1777, total - i));

	done = true;
	reader.join();

	BOOST_CHECK_EQUAL(mismatches.load(), 0u);
	BOOST_CHECK_GT(reads.load(), 0u);
	BOOST_CHECK_EQUAL(segment->first_sample(), total - capacity);
	check_logic_content(segment, 1, total - capacity, total);
}

BOOST_AUTO_TEST_SUITE_END()
