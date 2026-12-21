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

#ifndef RISETIME_TEST_DATA_PROTOCOLSIGNALS_HPP
#define RISETIME_TEST_DATA_PROTOCOLSIGNALS_HPP

// Synthetic bus signals, as edge lists, for the protocol detection tests.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <pv/data/protocoldetect.hpp>

namespace protocolsignals {

const double SampleRate = 10e6;

/// One logic line being drawn, edge by edge.
struct Line
{
	pv::data::protocoldetect::ChannelEdges edges;
	bool level;

	Line(const char *name, bool initial) :
		level(initial)
	{
		edges.name = name;
		edges.initial = initial;
	}

	void set(uint64_t t, bool value)
	{
		if (value != level) {
			edges.edges.push_back(t);
			level = value;
		}
	}

	void finish(uint64_t end) { edges.end = end; }
};

/// SCL and SDA: one transfer (START, bytes with ACK, STOP) per list.
inline std::vector<Line> i2c_signal(double samplerate, double rate,
	const std::vector<std::vector<uint8_t>> &transfers)
{
	Line scl("SCL", true), sda("SDA", true);
	const uint64_t half = (uint64_t)(samplerate / rate / 2);
	const uint64_t quarter = half / 4;
	uint64_t t = 20 * half;
	for (const std::vector<uint8_t> &bytes : transfers) {
		sda.set(t, false);           // START
		t += half;
		scl.set(t, false);
		for (const uint8_t byte : bytes)
			for (int bit = 8; bit >= 0; bit--) {
				const bool value = (bit > 0) ? ((byte >> (bit - 1)) & 1) : false;
				t += quarter;
				sda.set(t, value);
				t += half - quarter;
				scl.set(t, true);
				t += half;
				scl.set(t, false);
			}
		t += quarter;                // STOP
		sda.set(t, false);
		t += half - quarter;
		scl.set(t, true);
		t += quarter;
		sda.set(t, true);
		t += 20 * half;
	}
	scl.finish(t);
	sda.finish(t);
	return {scl, sda};
}

/// CLK, MOSI, MISO and, with select, an active-low CS: one burst per byte.
inline std::vector<Line> spi_signal(double samplerate, double rate, int cpol,
	int cpha, bool select, const std::vector<uint8_t> &mosi_bytes,
	const std::vector<uint8_t> &miso_bytes)
{
	Line clk("CLK", cpol), mosi("MOSI", false), miso("MISO", false),
		cs("CS", true);
	const uint64_t half = (uint64_t)(samplerate / rate / 2);
	uint64_t t = 10 * half;
	for (size_t i = 0; i < mosi_bytes.size(); i++) {
		cs.set(t, false);
		t += half;
		for (int bit = 7; bit >= 0; bit--) {
			const bool out = (mosi_bytes[i] >> bit) & 1;
			const bool in = (miso_bytes[i] >> bit) & 1;
			// Mode 0 and 2: valid before the leading edge, changed after
			// the trailing one. Mode 1 and 3: changed after the leading
			// edge, sampled at the trailing one.
			if (cpha == 0) {
				mosi.set(t - half / 2, out);
				miso.set(t - half / 2, in);
			}
			clk.set(t, !cpol);           // leading edge
			if (cpha == 1) {
				mosi.set(t + 2, out);
				miso.set(t + 2, in);
			}
			t += half;
			clk.set(t, cpol);            // trailing edge
			t += half;
		}
		t += half;
		cs.set(t, true);
		t += 8 * half;
	}
	std::vector<Line> lines = {clk, mosi, miso};
	if (select)
		lines.push_back(cs);
	for (Line &line : lines)
		line.finish(t);
	return lines;
}

/// One 1-Wire line: a reset with presence, then bytes (LSB first), resets times.
inline std::vector<Line> onewire_signal(double samplerate,
	const std::vector<uint8_t> &bytes, int resets)
{
	Line owr("OWR", true);
	const double us = samplerate / 1e6;
	uint64_t t = (uint64_t)(100 * us);
	for (int r = 0; r < resets; r++) {
		owr.set(t, false);
		t += (uint64_t)(500 * us);
		owr.set(t, true);
		t += (uint64_t)(30 * us);
		owr.set(t, false);               // presence
		t += (uint64_t)(120 * us);
		owr.set(t, true);
		t += (uint64_t)(350 * us);
		for (const uint8_t byte : bytes)
			for (int bit = 0; bit < 8; bit++) {
				const bool one = (byte >> bit) & 1;
				owr.set(t, false);
				t += (uint64_t)((one ? 6 : 60) * us);
				owr.set(t, true);
				t += (uint64_t)((one ? 64 : 10) * us);
			}
		t += (uint64_t)(1000 * us);
	}
	owr.finish(t);
	return {owr};
}

/// CAN data frames with stuffing, correct CRC and an ACK: standard frames,
/// extended ones for identifiers above 0x7ff. With bad_crc, every CRC is
/// off by one bit.
inline std::vector<Line> can_signal(double samplerate, double bitrate,
	const std::vector<std::pair<int, std::vector<uint8_t>>> &frames,
	bool bad_crc = false)
{
	Line can("CAN", true);
	const double bit = samplerate / bitrate;
	double t = 20 * bit;
	const auto send = [&](bool value) {
		can.set((uint64_t)t, value);
		t += bit;
	};

	for (const auto &frame : frames) {
		std::vector<bool> bits;
		const auto add = [&](uint32_t value, int count) {
			for (int i = count - 1; i >= 0; i--)
				bits.push_back((value >> i) & 1);
		};
		add(0, 1);                                 // SOF
		if (frame.first > 0x7ff) {
			add(frame.first >> 18, 11);            // base identifier
			add(1, 1);                             // SRR
			add(1, 1);                             // IDE
			add(frame.first & 0x3ffff, 18);        // identifier extension
			add(0, 1);                             // RTR
			add(0, 1);                             // r1
			add(0, 1);                             // r0
		} else {
			add(frame.first, 11);                  // identifier
			add(0, 1);                             // RTR
			add(0, 1);                             // IDE
			add(0, 1);                             // r0
		}
		add(frame.second.size(), 4);               // DLC
		for (const uint8_t byte : frame.second)
			add(byte, 8);
		uint32_t crc = 0;
		for (const bool b : bits) {
			const bool next = b != (((crc >> 14) & 1) == 1);
			crc = (crc << 1) & 0x7fff;
			if (next)
				crc ^= 0x4599;
		}
		add(bad_crc ? (crc ^ 1) : crc, 15);

		// Stuffing from SOF to the end of the CRC.
		int run = 0;
		bool last = true;
		for (const bool b : bits) {
			send(b);
			run = (b == last) ? run + 1 : 1;
			last = b;
			if (run == 5) {
				send(!b);
				last = !b;
				run = 1;
			}
		}
		send(true);                                // CRC delimiter
		send(false);                               // ACK slot
		send(true);                                // ACK delimiter
		for (int i = 0; i < 7 + 3 + 10; i++)       // EOF, intermission, idle
			send(true);
	}
	can.finish((uint64_t)t);
	return {can};
}

/// One UART line, 8N1, idle high.
inline Line uart_signal(double samplerate, double baud, const std::string &text,
	const char *name)
{
	Line line(name, true);
	const double bit = samplerate / baud;
	double t = 20 * bit;
	for (const char c : text) {
		line.set((uint64_t)t, false);
		t += bit;
		for (int i = 0; i < 8; i++) {
			line.set((uint64_t)t, (c >> i) & 1);
			t += bit;
		}
		line.set((uint64_t)t, true);
		t += 2 * bit;
	}
	line.finish((uint64_t)t);
	return line;
}

} // namespace protocolsignals

#endif // RISETIME_TEST_DATA_PROTOCOLSIGNALS_HPP
