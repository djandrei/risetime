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
#include <random>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <pv/data/protocoldetect.hpp>

#include "protocolsignals.hpp"

using namespace pv::data::protocoldetect;
using namespace protocolsignals;

using std::vector;

namespace {

const Candidate* find(const vector<Candidate> &found, const char *protocol)
{
	for (const Candidate &candidate : found)
		if (candidate.protocol == protocol)
			return &candidate;
	return nullptr;
}

vector<ChannelEdges> edges_of(const vector<Line> &lines)
{
	vector<ChannelEdges> result;
	for (const Line &line : lines)
		result.push_back(line.edges);
	return result;
}

// The part of each channel from sample from to sample to, as a capture
// that started and ended there would hold it.
vector<ChannelEdges> cut(const vector<ChannelEdges> &channels, uint64_t from,
	uint64_t to)
{
	vector<ChannelEdges> result;
	for (const ChannelEdges &channel : channels) {
		ChannelEdges part = channel;
		part.initial = channel.level_at(from);
		part.edges.clear();
		for (const uint64_t edge : channel.edges)
			if ((edge > from) && (edge < to))
				part.edges.push_back(edge);
		part.start = from;
		part.end = to;
		result.push_back(part);
	}
	return result;
}

// The first sample after the n-th edge of a channel (counted from 0).
uint64_t after_edge(const ChannelEdges &channel, size_t n)
{
	return channel.edges.at(n) + 1;
}

} // namespace

BOOST_AUTO_TEST_SUITE(ProtocolDetectTest)

BOOST_AUTO_TEST_CASE(LevelsAndWidths)
{
	Line line("D0", true);
	line.set(10, false);
	line.set(25, true);
	line.finish(40);
	const ChannelEdges &edges = line.edges;
	BOOST_CHECK(edges.level_at(0));
	BOOST_CHECK(edges.level_at(9));
	BOOST_CHECK(!edges.level_at(10));
	BOOST_CHECK(!edges.level_at(24));
	BOOST_CHECK(edges.level_at(25));
	BOOST_CHECK(edges.final_level());
	BOOST_CHECK(edges.widths() == vector<uint64_t>({15}));
	BOOST_CHECK(edges.edge_near(11, 1));
	BOOST_CHECK(!edges.edge_near(12, 1));
}

BOOST_AUTO_TEST_CASE(I2C)
{
	for (const double rate : {100e3, 400e3}) {
		const vector<Line> lines = i2c_signal(SampleRate, rate,
			{{0xa0, 0x00, 0x41}, {0xa1, 0x55}, {0x3c << 1, 0x12, 0x34, 0x56}});
		// Clock and data in either order.
		for (const bool swapped : {false, true}) {
			vector<ChannelEdges> channels = edges_of(lines);
			if (swapped)
				std::swap(channels[0], channels[1]);
			const vector<Candidate> found = detect_all(channels, SampleRate);
			const Candidate *const i2c = find(found, "i2c");
			BOOST_REQUIRE(i2c);
			BOOST_CHECK_GE(i2c->score, 0.9);
			BOOST_CHECK(i2c->channels.at("scl") == "SCL");
			BOOST_CHECK(i2c->channels.at("sda") == "SDA");
			BOOST_CHECK(i2c->evidence.contains("3 START"));
			BOOST_CHECK(!find(found, "spi"));
		}
	}
}

BOOST_AUTO_TEST_CASE(SPIModes)
{
	for (int mode = 0; mode < 4; mode++)
		for (const bool select : {true, false}) {
			const int cpol = mode >> 1, cpha = mode & 1;
			const vector<Line> lines = spi_signal(SampleRate, 1e6, cpol, cpha,
				select, {0x9f, 0x00, 0x00, 0xa5}, {0xff, 0xef, 0x40, 0x18});
			const vector<Candidate> found = detect_all(edges_of(lines), SampleRate);
			const Candidate *const spi = find(found, "spi");
			BOOST_REQUIRE_MESSAGE(spi, "mode " << mode << " select " << select);
			BOOST_CHECK_GE(spi->score, 0.8);
			BOOST_CHECK(spi->channels.at("clk") == "CLK");
			BOOST_CHECK_EQUAL(spi->options.value("cpol").toInt(), cpol);
			BOOST_CHECK_EQUAL(spi->options.value("cpha").toInt(), cpha);
			BOOST_CHECK(spi->channels.count("mosi"));
			BOOST_CHECK(spi->channels.count("miso"));
			if (select) {
				BOOST_CHECK(spi->channels.at("cs") == "CS");
				BOOST_CHECK(spi->options.value("cs_polarity").toString() ==
					"active-low");
			} else
				BOOST_CHECK(!spi->channels.count("cs"));
			BOOST_CHECK(!find(found, "i2c"));
		}
}

BOOST_AUTO_TEST_CASE(OneWire)
{
	const vector<Line> lines = onewire_signal(1e6, {0xcc, 0x44}, 3);
	const vector<Candidate> found = detect_all(edges_of(lines), 1e6);
	const Candidate *const wire = find(found, "onewire_link");
	BOOST_REQUIRE(wire);
	BOOST_CHECK_GE(wire->score, 0.9);
	BOOST_CHECK(wire->channels.at("owr") == "OWR");
	BOOST_CHECK(wire->evidence.contains("3 reset pulses with 3 presence"));

	// Too slow a sample rate to tell slots apart.
	BOOST_CHECK(!find(detect_all(edges_of(lines), 100e3), "onewire_link"));
}

// A capture can start and end inside a pulse of a line that rests high:
// inside a 1-Wire reset, an I²C transfer or a CAN frame. The line still
// rests high (seen live: 1 in 8 captures of an ESP32's 1-Wire line began
// inside a reset).
BOOST_AUTO_TEST_CASE(StartAndEndInsideAPulse)
{
	{
		const vector<ChannelEdges> wire = edges_of(onewire_signal(1e6, {0xcc, 0x44}, 3));
		// From inside the first reset (edges 0 and 1) to inside a slot of the
		// last byte.
		const vector<ChannelEdges> part = cut(wire, after_edge(wire[0], 0),
			after_edge(wire[0], wire[0].edges.size() - 2));
		BOOST_REQUIRE(!part[0].initial && !part[0].final_level());
		const Candidate *const found = find(detect_all(part, 1e6), "onewire_link");
		BOOST_REQUIRE(found);
		BOOST_CHECK(found->evidence.contains("2 reset pulses with 2 presence"));
	}
	{
		// Data without long runs of zeros: here the gaps between transfers are
		// short (10 bits), and a data line low for longer than them, cut at
		// both ends, cannot be told from one that rests low.
		const vector<ChannelEdges> bus = edges_of(i2c_signal(SampleRate, 100e3,
			{{0xa0, 0x55}, {0xa1, 0x55}, {0x3c << 1, 0x5a, 0x34, 0x56}}));
		// From after the first START (SDA low) to inside the last transfer.
		const vector<ChannelEdges> part = cut(bus, after_edge(bus[1], 0),
			after_edge(bus[1], bus[1].edges.size() - 2));
		BOOST_REQUIRE(!part[1].initial && !part[1].final_level());
		const Candidate *const found = find(detect_all(part, SampleRate), "i2c");
		BOOST_REQUIRE(found);
		BOOST_CHECK(found->channels.at("sda") == "SDA");
	}
	{
		std::vector<std::pair<int, std::vector<uint8_t>>> frames;
		for (int n = 0; n < 6; n++)
			frames.push_back({0x100 + n, {(uint8_t)n, 0x55}});
		const vector<ChannelEdges> bus = edges_of(can_signal(SampleRate, 500e3, frames));
		// From inside the first frame's start of frame to inside the last frame.
		const vector<ChannelEdges> part = cut(bus, after_edge(bus[0], 0),
			after_edge(bus[0], bus[0].edges.size() - 2));
		BOOST_REQUIRE(!part[0].initial && !part[0].final_level());
		const Candidate *const found = find(detect_all(part, SampleRate), "can");
		BOOST_REQUIRE(found);
		BOOST_CHECK_MESSAGE(found->evidence.contains("4 of 4 frames have a valid CRC"),
			found->evidence.toStdString());
	}
}

BOOST_AUTO_TEST_CASE(CAN)
{
	const vector<Line> lines = can_signal(SampleRate, 500e3,
		{{0x123, {0x11, 0x22, 0x33}}, {0x7ff, {}}, {0x0f0, {0x00, 0x00, 0xff}}});
	const vector<Candidate> found = detect_all(edges_of(lines), SampleRate);
	const Candidate *const can = find(found, "can");
	BOOST_REQUIRE(can);
	BOOST_CHECK_GE(can->score, 0.9);
	BOOST_CHECK(can->channels.at("can_rx") == "CAN");
	BOOST_CHECK_EQUAL(can->options.value("nominal_bitrate").toLongLong(), 500000);
	BOOST_CHECK_MESSAGE(can->evidence.contains("3 of 3 frames have a valid CRC"),
		can->evidence.toStdString());
}

BOOST_AUTO_TEST_CASE(CANExtendedFrames)
{
	const vector<Line> lines = can_signal(SampleRate, 125e3,
		{{0x1234567, {0xde, 0xad}}, {0x0abcdef, {}}, {0x123, {0x01}}});
	const Candidate *const can = find(detect_all(edges_of(lines), SampleRate), "can");
	BOOST_REQUIRE(can);
	BOOST_CHECK_MESSAGE(can->evidence.contains("3 of 3 frames have a valid CRC"),
		can->evidence.toStdString());
}

BOOST_AUTO_TEST_CASE(CANStuffBitAfterTheCRC)
{
	// Stuffing covers the CRC: a CRC ending in five equal bits is followed
	// by a stuff bit before the delimiter (about one frame in sixteen).
	vector<std::pair<int, vector<uint8_t>>> frames;
	for (int n = 0; n < 64; n++)
		frames.push_back({0x100 + n, {(uint8_t)n, (uint8_t)(3 * n)}});
	const vector<Line> lines = can_signal(SampleRate, 125e3, frames);
	const Candidate *const can = find(detect_all(edges_of(lines), SampleRate), "can");
	BOOST_REQUIRE(can);
	BOOST_CHECK_MESSAGE(can->evidence.contains("64 of 64 frames have a valid CRC"),
		can->evidence.toStdString());
}

BOOST_AUTO_TEST_CASE(CANWithWrongCRCIsNotCAN)
{
	// Timing and stuffing as on a CAN bus, but no frame checks out.
	const vector<Line> lines = can_signal(SampleRate, 500e3,
		{{0x123, {0x11, 0x22, 0x33}}, {0x7ff, {}}, {0x0f0, {0x00, 0x00, 0xff}}},
		true);
	BOOST_CHECK(!find(detect_all(edges_of(lines), SampleRate), "can"));
}

BOOST_AUTO_TEST_CASE(I2CDataIsNotCAN)
{
	// The data line of an ESP32 writing to an absent device (address 0x50,
	// not acknowledged) at 93.75 kHz, captured at 12 MHz: the edges of one
	// transfer as recorded, every 10 ms. It looked like CAN at 100 kbit/s,
	// and the can decoder, which checks no CRC, decoded it without a warning.
	const uint64_t transfer[] = {0, 98, 218, 354, 474, 1123, 1243, 1350};
	ChannelEdges sda;
	sda.name = "SDA";
	sda.initial = true;
	sda.start = 0;
	for (uint64_t t = 1000; t + 2000 < 12000000; t += 120000)
		for (const uint64_t offset : transfer)
			sda.edges.push_back(t + offset);
	sda.end = 12000000;
	BOOST_CHECK(detect_can({sda}, 12e6).empty());
}

BOOST_AUTO_TEST_CASE(UARTTextIsNotCAN)
{
	// 125000 baud is also a CAN rate; the spaces make runs of 6 low bits.
	for (const double baud : {115200.0, 125000.0}) {
		const vector<Line> lines = {uart_signal(SampleRate, baud,
			"Hello from the bench, all is well\r\n", "TX")};
		BOOST_CHECK(!find(detect_all(edges_of(lines), SampleRate), "can"));
	}
}

BOOST_AUTO_TEST_CASE(FreeRunningClockIsNotSPI)
{
	// A clock that never stops, with a quiet line next to it that changes
	// a few times: one burst and no chip select. Also with 25 % duty.
	for (const uint64_t high : {500u, 250u}) {
		Line clock("CLOCK", false), line("LINE", false);
		for (int i = 0; i < 400; i++) {
			clock.set(i * 1000 + 100, true);
			clock.set(i * 1000 + 100 + high, false);
		}
		for (int i = 0; i < 5; i++) {
			line.set(10000 + i * 70000 + 700, true);
			line.set(10000 + i * 70000 + 1700, false);
		}
		clock.finish(400 * 1000 + 500);
		line.finish(400 * 1000 + 500);
		BOOST_CHECK(!find(detect_all(edges_of({clock, line}), SampleRate), "spi"));
	}
}

BOOST_AUTO_TEST_CASE(NothingInOtherSignals)
{
	// A clock, PWM, noise, an idle line, and a clock with noise next to it.
	Line clock("CLOCK", false), pwm("PWM", false), noise("NOISE", true),
		idle("IDLE", true);
	std::mt19937 random(7);
	uint64_t t = 0;
	for (int i = 0; i < 2000; i++) {
		clock.set(i * 500 + 250, true);
		clock.set(i * 500 + 500, false);
		pwm.set(i * 1000 + 100 + (i % 7) * 50, true);
		pwm.set(i * 1000 + 1000, false);
		t += 20 + random() % 400;
		noise.set(t, !noise.level);
	}
	noise.set(t + 10, true);
	for (Line *line : {&clock, &pwm, &noise, &idle})
		line->finish(2000 * 1000 + 1000);

	const vector<Candidate> found = detect_all(
		edges_of({clock, pwm, noise, idle}), SampleRate);
	for (const Candidate &candidate : found)
		BOOST_TEST_MESSAGE(candidate.protocol.toStdString() << " " <<
			candidate.score << " " << candidate.evidence.toStdString());
	BOOST_CHECK(found.empty());
}

BOOST_AUTO_TEST_CASE(BusiestWindow)
{
	// A range shorter than the window: all of it.
	BOOST_CHECK_EQUAL(busiest_window({10, 20}, 5, 100, 1000), 5u);
	// No edges: the start of the range.
	BOOST_CHECK_EQUAL(busiest_window({}, 0, 10000, 1000), 0u);

	// A few edges early, a burst late: the window starts a twentieth of
	// its length before the burst.
	vector<uint64_t> edges = {100, 200};
	for (uint64_t t = 6000; t < 6800; t += 10)
		edges.push_back(t);
	BOOST_CHECK_EQUAL(busiest_window(edges, 0, 10000, 1000), 6000u - 50);

	// A burst at the very end: the window ends with the range.
	edges = {100};
	for (uint64_t t = 9800; t < 10000; t += 10)
		edges.push_back(t);
	BOOST_CHECK_EQUAL(busiest_window(edges, 0, 10000, 1000), 9000u);
}

BOOST_AUTO_TEST_CASE(CheckedConfidence)
{
	// Verified without warnings: above the timing score, more so with more
	// units decoded; never above 1.
	const double clean = checked_confidence(0.68, 1000, 0);
	BOOST_CHECK_GT(clean, 0.68);
	BOOST_CHECK_LE(clean, 1.0);
	BOOST_CHECK_GT(clean, checked_confidence(0.68, 2, 0));
	BOOST_CHECK_GE(checked_confidence(0.68, 2, 0), 0.68);

	// The demo device's false CAN: 7789 warnings in 3895 frames.
	BOOST_CHECK_LT(checked_confidence(0.71, 3895, 7789), 0.3);
	// Nothing decoded where the channel is busiest.
	BOOST_CHECK_LT(checked_confidence(0.8, 0, 0), 0.3);
	// More warnings, less confidence.
	BOOST_CHECK_GT(checked_confidence(0.8, 1000, 10),
		checked_confidence(0.8, 1000, 100));
	BOOST_CHECK_GT(checked_confidence(0.8, 1000, 100),
		checked_confidence(0.8, 1000, 300));
}

BOOST_AUTO_TEST_SUITE_END()
