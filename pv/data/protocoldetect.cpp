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

#include "protocoldetect.hpp"

#include <algorithm>
#include <cmath>

using std::vector;

namespace pv {
namespace data {
namespace protocoldetect {

const double MinimumScore = 0.5;

bool ChannelEdges::level_at(uint64_t t) const
{
	const size_t passed = std::upper_bound(edges.begin(), edges.end(), t) -
		edges.begin();
	return initial != (passed % 2 == 1);
}

bool ChannelEdges::final_level() const
{
	return initial != (edges.size() % 2 == 1);
}

vector<uint64_t> ChannelEdges::widths() const
{
	vector<uint64_t> result;
	for (size_t i = 1; i < edges.size(); i++)
		result.push_back(edges[i] - edges[i - 1]);
	return result;
}

bool ChannelEdges::edge_near(uint64_t t, uint64_t distance) const
{
	const uint64_t low = (t > distance) ? t - distance : 0;
	const auto it = std::lower_bound(edges.begin(), edges.end(), low);
	return (it != edges.end()) && (*it <= t + distance);
}

static double median(vector<uint64_t> values)
{
	if (values.empty())
		return 0;
	std::sort(values.begin(), values.end());
	return values[values.size() / 2];
}

static QString percent(double fraction)
{
	return QString::number(std::round(fraction * 1000) / 10) + " %";
}

static QString frequency_text(double hz)
{
	if (hz >= 1e6)
		return QString("%1 MHz").arg(std::round(hz / 1e4) / 100);
	if (hz >= 1e3)
		return QString("%1 kHz").arg(std::round(hz / 10) / 100);
	return QString("%1 Hz").arg(std::round(hz));
}

/// Whether a channel rests high.
static bool idle_high(const ChannelEdges &channel)
{
	// High at both ends, or, since a capture can start or end inside a
	// pulse (a 1-Wire reset, an I²C transfer, a CAN frame), high in the
	// longest stretch without an edge, the stretches before the first and
	// after the last edge included. (Either alone is not enough: a busy
	// I²C data line can be low longer than its idle gaps.)
	if (channel.initial && channel.final_level())
		return true;
	if (channel.edges.empty())
		return false;
	uint64_t longest = channel.edges.front() - channel.start;
	bool level = channel.initial, longest_level = channel.initial;
	for (size_t i = 1; i < channel.edges.size(); i++) {
		level = !level;
		if (channel.edges[i] - channel.edges[i - 1] > longest) {
			longest = channel.edges[i] - channel.edges[i - 1];
			longest_level = level;
		}
	}
	if (channel.end - channel.edges.back() > longest)
		longest_level = channel.final_level();
	return longest_level;
}

/*
 * I2C: SCL and SDA both rest high. SDA changes while SCL is low, except
 * for START (SDA falls while SCL is high) and STOP (SDA rises while SCL is
 * high). Between a START and the next START or STOP, SCL pulses 9 times
 * per byte (8 bits and the acknowledge).
 */
static bool score_i2c(const ChannelEdges &scl, const ChannelEdges &sda,
	double samplerate, Candidate &candidate)
{
	if (!idle_high(scl) || !idle_high(sda) || (scl.edges.size() < 18) ||
		(sda.edges.size() < 2))
		return false;

	// Conditions in time order: true for START, false for STOP.
	vector<std::pair<uint64_t, bool>> conditions;
	size_t together = 0;
	for (const uint64_t edge : sda.edges) {
		if (scl.edge_near(edge, 1)) {
			together++;
			continue;
		}
		if (!scl.level_at(edge))
			continue; // data changing while SCL is low
		const bool rising = sda.level_at(edge);
		conditions.emplace_back(edge, !rising);
	}

	size_t starts = 0, stops = 0;
	for (const auto &condition : conditions)
		(condition.second ? starts : stops)++;
	if (starts == 0)
		return false;

	const double clean = (double)(sda.edges.size() - together) /
		sda.edges.size();
	if (clean < 0.8)
		return false;

	// Clock pulses per transfer, from a START to the next condition.
	size_t transfers = 0, whole_bytes = 0;
	vector<uint64_t> periods;
	for (size_t i = 0; i + 1 < conditions.size(); i++) {
		if (!conditions[i].second)
			continue;
		const uint64_t from = conditions[i].first;
		const uint64_t to = conditions[i + 1].first;
		const auto first = std::upper_bound(scl.edges.begin(),
			scl.edges.end(), from);
		const auto last = std::lower_bound(scl.edges.begin(),
			scl.edges.end(), to);
		// Whole clock pulses only: the rise before a STOP or a repeated
		// START has no fall before the condition.
		size_t rising = 0;
		uint64_t previous_rise = 0;
		for (auto it = first; it != last; ++it)
			if (scl.level_at(*it) && (it + 1 != last)) {
				if (rising > 0)
					periods.push_back(*it - previous_rise);
				previous_rise = *it;
				rising++;
			}
		transfers++;
		if ((rising > 0) && (rising % 9 == 0))
			whole_bytes++;
	}
	if (transfers == 0)
		return false;

	// Noise on two lines makes many short "transfers"; I2C makes whole
	// bytes in nearly all of them.
	const double bytes_fit = (double)whole_bytes / transfers;
	if (bytes_fit < 0.6)
		return false;
	candidate.protocol = "i2c";
	candidate.score = 0.4 * clean + 0.4 * bytes_fit + (stops > 0 ? 0.2 : 0);
	candidate.channels = {{"scl", scl.name}, {"sda", sda.name}};
	const double period = median(periods);
	candidate.evidence = QString("%1 START and %2 STOP conditions; %3 of the "
		"SDA edges fall while SCL is low or form a condition; %4 of %5 "
		"transfers have 9 clock pulses per byte")
		.arg(starts).arg(stops).arg(percent(clean)).arg(whole_bytes)
		.arg(transfers);
	if (period > 0)
		candidate.evidence += "; SCL about " +
			frequency_text(samplerate / period);
	return true;
}

vector<Candidate> detect_i2c(const vector<ChannelEdges> &channels,
	double samplerate)
{
	vector<Candidate> result;
	for (size_t a = 0; a < channels.size(); a++)
		for (size_t b = a + 1; b < channels.size(); b++) {
			// Either one can be the clock; keep the better reading.
			Candidate first, second;
			const bool one = score_i2c(channels[a], channels[b], samplerate, first);
			const bool other = score_i2c(channels[b], channels[a], samplerate, second);
			const Candidate *best = nullptr;
			if (one && (!other || (first.score >= second.score)))
				best = &first;
			else if (other)
				best = &second;
			if (best && (best->score >= MinimumScore))
				result.push_back(*best);
		}
	return result;
}

/// Groups of edges separated by more than gap samples.
static vector<std::pair<size_t, size_t>> bursts(const vector<uint64_t> &edges,
	double gap)
{
	vector<std::pair<size_t, size_t>> result;
	size_t first = 0;
	for (size_t i = 1; i <= edges.size(); i++)
		if ((i == edges.size()) || (edges[i] - edges[i - 1] > gap)) {
			result.emplace_back(first, i - 1);
			first = i;
		}
	return result;
}

/*
 * SPI: the clock runs in bursts of 8 pulses per word and rests at one
 * level (CPOL) between them. Data lines change after one kind of clock
 * edge only, so they are sampled on the other (which, with CPOL, gives
 * CPHA). A chip select, if there is one, stays at its active level for
 * the whole of each burst.
 */
static bool score_spi(const vector<ChannelEdges> &channels, size_t clock_index,
	double samplerate, Candidate &candidate)
{
	const ChannelEdges &clock = channels[clock_index];
	if (clock.edges.size() < 16)
		return false;

	vector<uint64_t> widths = clock.widths();
	std::sort(widths.begin(), widths.end());
	const double half = widths[widths.size() / 4];
	if (half < 1)
		return false;
	const auto groups = bursts(clock.edges, 4 * half);

	// Bursts whose clock starts and ends at the same resting level.
	size_t bytes = 0, counted = 0, rest_high = 0;
	for (const auto &group : groups) {
		const size_t edges = group.second - group.first + 1;
		if (edges < 2)
			continue;
		counted++;
		const bool rest = !clock.level_at(clock.edges[group.first]);
		if (rest)
			rest_high++;
		if ((edges % 2 == 0) && ((edges / 2) % 8 == 0))
			bytes++;
	}
	if ((counted == 0) || (bytes == 0))
		return false;
	const double bytes_fit = (double)bytes / counted;
	if (bytes_fit < 0.7)
		return false;
	const bool cpol = 2 * rest_high > counted;

	// An SPI clock has about equal high and low halves inside its bursts.
	vector<uint64_t> high_halves, low_halves;
	for (const auto &group : groups)
		for (size_t i = group.first; i < group.second; i++)
			(clock.level_at(clock.edges[i]) ? high_halves : low_halves)
				.push_back(clock.edges[i + 1] - clock.edges[i]);
	const double high_half = median(high_halves), low_half = median(low_halves);
	if ((high_half <= 0) || (low_half <= 0) || (high_half > 1.67 * low_half) ||
		(low_half > 1.67 * high_half))
		return false;

	// Data lines: which clock edge their edges inside bursts follow.
	struct Data { size_t index; double share; bool after_rising; };
	vector<Data> data;
	vector<size_t> others;
	for (size_t i = 0; i < channels.size(); i++) {
		if (i == clock_index)
			continue;
		const ChannelEdges &line = channels[i];
		size_t after_rising = 0, after_falling = 0;
		for (const auto &group : groups) {
			const uint64_t from = clock.edges[group.first];
			const uint64_t to = clock.edges[group.second];
			for (auto it = std::lower_bound(line.edges.begin(),
				line.edges.end(), from); (it != line.edges.end()) && (*it <= to);
				++it) {
				// The clock edge at or before this one.
				const auto clock_edge = std::upper_bound(clock.edges.begin(),
					clock.edges.end(), *it) - 1;
				if (clock.level_at(*clock_edge))
					after_rising++;
				else
					after_falling++;
			}
		}
		const size_t inside = after_rising + after_falling;
		if ((inside >= 4) && (line.edges.size() <= clock.edges.size())) {
			const double share = (double)std::max(after_rising, after_falling) /
				inside;
			if (share >= 0.9) {
				data.push_back({i, share, after_rising > after_falling});
				continue;
			}
		}
		others.push_back(i);
	}
	if (data.empty())
		return false;

	// The data lines agree on the edge they change after.
	size_t rising_votes = 0;
	for (const Data &line : data)
		if (line.after_rising)
			rising_votes++;
	const bool change_after_rising = 2 * rising_votes >= data.size();
	vector<Data> agreeing;
	double share_sum = 0;
	for (const Data &line : data)
		if (line.after_rising == change_after_rising) {
			agreeing.push_back(line);
			share_sum += line.share;
		}
	const double alignment = share_sum / agreeing.size();

	// Sampled on the other edge; the leading edge leaves the resting level.
	const bool sample_rising = !change_after_rising;
	const bool leading_rising = !cpol;
	const int cpha = (sample_rising == leading_rising) ? 0 : 1;

	// A chip select: no edge during any burst, the same level in all.
	QString select;
	bool select_low = true;
	for (const size_t index : others) {
		const ChannelEdges &line = channels[index];
		if (line.edges.empty())
			continue;
		size_t fitting = 0, low = 0;
		for (const auto &group : groups) {
			const uint64_t from = clock.edges[group.first];
			const uint64_t to = clock.edges[group.second];
			const auto it = std::lower_bound(line.edges.begin(),
				line.edges.end(), from);
			if ((it != line.edges.end()) && (*it <= to))
				continue;
			fitting++;
			if (!line.level_at(from))
				low++;
		}
		if ((fitting >= 0.9 * groups.size()) &&
			((low == fitting) || (low == 0))) {
			select = line.name;
			select_low = (low == fitting);
			break;
		}
	}

	// One endless burst without a chip select is a clock, not a bus.
	if ((counted < 2) && select.isEmpty())
		return false;

	candidate.protocol = "spi";
	candidate.score = 0.4 * bytes_fit + 0.4 * alignment +
		(select.isEmpty() ? 0.1 : 0.2);
	candidate.channels["clk"] = clock.name;
	candidate.channels["mosi"] = channels[agreeing[0].index].name;
	if (agreeing.size() > 1)
		candidate.channels["miso"] = channels[agreeing[1].index].name;
	if (!select.isEmpty())
		candidate.channels["cs"] = select;
	candidate.options["cpol"] = cpol ? 1 : 0;
	candidate.options["cpha"] = cpha;
	if (!select.isEmpty())
		candidate.options["cs_polarity"] = select_low ? "active-low" :
			"active-high";

	const double period = 2 * half;
	candidate.evidence = QString("%1 of %2 clock bursts hold whole bytes "
		"(8 pulses each); the clock rests %3 (CPOL %4); data changes after "
		"the %5 edge on %6 of its edges (CPHA %7); clock about %8")
		.arg(bytes).arg(counted).arg(cpol ? "high" : "low").arg(cpol ? 1 : 0)
		.arg(change_after_rising ? "rising" : "falling").arg(percent(alignment))
		.arg(cpha).arg(frequency_text(samplerate / period));
	candidate.evidence += select.isEmpty() ? QString("; no chip select found") :
		QString("; %1 is an %2 chip select").arg(select,
			select_low ? "active-low" : "active-high");
	if (agreeing.size() > 1)
		candidate.evidence += "; which data line is MOSI and which MISO "
			"cannot be told from the signals";
	return true;
}

vector<Candidate> detect_spi(const vector<ChannelEdges> &channels,
	double samplerate)
{
	vector<Candidate> result;
	for (size_t i = 0; i < channels.size(); i++) {
		Candidate candidate;
		if (score_spi(channels, i, samplerate, candidate) &&
			(candidate.score >= MinimumScore))
			result.push_back(candidate);
	}
	return result;
}

/*
 * 1-Wire: the line rests high. A reset is a low of 480 to 960 us; the
 * devices answer with a presence low of 60 to 240 us, 15 to 60 us after
 * the line is released. Bits are time slots with lows of 1 to 120 us.
 */
static bool score_onewire(const ChannelEdges &line, double samplerate,
	Candidate &candidate)
{
	// At least 4 samples per microsecond would be better; 250 kHz still
	// tells resets, presence pulses and slots apart.
	if (!idle_high(line) || (samplerate < 250e3) || (line.edges.size() < 4))
		return false;

	const double us = samplerate / 1e6;
	size_t resets = 0, presences = 0, slots = 0, others = 0;
	for (size_t i = 0; i + 1 < line.edges.size(); i++) {
		if (line.level_at(line.edges[i]))
			continue; // a rising edge
		const double low = (line.edges[i + 1] - line.edges[i]) / us;
		if ((low >= 400) && (low <= 1000)) {
			resets++;
			// The presence pulse after it: edges i + 2 (falling) and i + 3.
			if (i + 3 < line.edges.size()) {
				const double wait = (line.edges[i + 2] - line.edges[i + 1]) / us;
				const double pulse = (line.edges[i + 3] - line.edges[i + 2]) / us;
				if ((wait >= 10) && (wait <= 70) && (pulse >= 50) &&
					(pulse <= 300)) {
					presences++;
					i += 2;
				}
			}
		} else if (low <= 130)
			slots++;
		else
			others++;
	}
	if (resets == 0)
		return false;

	const double presence_share = (double)std::min(presences, resets) / resets;
	const double slot_share = (slots + others == 0) ? 0.5 :
		(double)slots / (slots + others);
	candidate.protocol = "onewire_link";
	candidate.score = 0.4 + 0.3 * presence_share + 0.3 * slot_share;
	candidate.channels = {{"owr", line.name}};
	candidate.evidence = QString("%1 reset pulses with %2 presence pulses; "
		"%3 of the other low pulses are time slots of 130 us or less")
		.arg(resets).arg(presences).arg(percent(slot_share));
	return true;
}

vector<Candidate> detect_onewire(const vector<ChannelEdges> &channels,
	double samplerate)
{
	vector<Candidate> result;
	for (const ChannelEdges &line : channels) {
		Candidate candidate;
		if (score_onewire(line, samplerate, candidate) &&
			(candidate.score >= MinimumScore))
			result.push_back(candidate);
	}
	return result;
}

static const double CanBitrates[] = {10e3, 20e3, 50e3, 83333, 100e3, 125e3,
	250e3, 500e3, 800e3, 1e6};

/*
 * Reads the classic CAN frames of line with bit bits per sample period
 * and counts those that check out: a frame starts with a falling edge after
 * at least 11 recessive bits; bits are sampled in their middle, from the
 * last edge on (edges fall on bit boundaries, as a controller resynchronises
 * on them); stuff bits are removed up to the end of the CRC, and a sixth
 * equal bit is an error; a standard or extended data or remote frame must
 * carry the CRC-15 of its bits from SOF to the end of the data, followed by
 * a recessive CRC delimiter, ACK delimiter and 7 end-of-frame bits.
 */
static void check_can_frames(const ChannelEdges &line, double bit,
	size_t &checked, size_t &valid)
{
	checked = valid = 0;
	const vector<uint64_t> &edges = line.edges;
	for (size_t start = 0; start < edges.size(); start++) {
		// SOF: a falling edge after at least 11 recessive bits.
		const uint64_t sof = edges[start];
		const uint64_t idle_from = (start == 0) ? line.start : edges[start - 1];
		if (line.level_at(sof) || !line.level_at(idle_from) ||
			(sof - idle_from < 11 * bit))
			continue;

		// Sample from the last edge on; next is the first edge not yet used.
		size_t next = start + 1;
		double reference = sof;
		long since = 0;
		bool ended = false;
		const auto sample = [&]() {
			double point = reference + (since + 0.5) * bit;
			if ((next < edges.size()) && (edges[next] < point)) {
				reference = edges[next];
				since = 0;
				point = reference + 0.5 * bit;
				while ((next < edges.size()) && (edges[next] <= reference))
					next++;
			}
			since++;
			if (point >= line.end) {
				ended = true;
				return true;
			}
			return line.level_at((uint64_t)point);
		};

		// Destuffed bits from SOF to the end of the CRC.
		vector<bool> bits;
		bool last = true, stuff_error = false;
		int run = 0;
		const auto read = [&](size_t count) {
			while (!ended && !stuff_error && (count > 0)) {
				const bool value = sample();
				if (run == 5) {
					// A stuff bit: it must differ, and starts the next run.
					if (value == last)
						stuff_error = true;
					last = value;
					run = 1;
					continue;
				}
				run = (value == last) ? run + 1 : 1;
				last = value;
				bits.push_back(value);
				count--;
			}
			return !ended && !stuff_error;
		};
		const auto field = [&](size_t first, size_t count) {
			uint32_t value = 0;
			for (size_t i = first; i < first + count; i++)
				value = (value << 1) | (bits[i] ? 1 : 0);
			return value;
		};

		// A frame that runs past the end of the range is not counted.
		const auto frame_valid = [&]() {
			// SOF, identifier, RTR or SRR, IDE.
			if (!read(14) || bits[0])
				return false;
			size_t dlc_at;
			bool remote;
			if (!bits[13]) {
				// Standard: r0, DLC.
				if (!read(5))
					return false;
				remote = bits[12];
				dlc_at = 15;
			} else {
				// Extended: identifier extension, RTR, r1, r0, DLC.
				if (!read(25))
					return false;
				remote = bits[32];
				dlc_at = 35;
			}
			const size_t bytes = remote ? 0 :
				std::min<uint32_t>(field(dlc_at, 4), 8);
			const size_t data_end = dlc_at + 4 + 8 * bytes;
			if (!read(8 * bytes + 15))
				return false;

			uint32_t crc = 0;
			for (size_t i = 0; i < data_end; i++) {
				const bool top = ((crc >> 14) & 1) != 0;
				crc = (crc << 1) & 0x7fff;
				if (bits[i] != top)
					crc ^= 0x4599;
			}
			if (crc != field(data_end, 15))
				return false;
			// Stuffing covers the CRC: after five equal bits at its end comes a
			// stuff bit.
			if ((run == 5) && (sample() == last))
				return false;

			// CRC delimiter, ACK slot (either level), ACK delimiter, EOF.
			bool tail = sample();
			sample();
			for (int i = 0; i < 8; i++)
				tail = sample() && tail;
			return tail;
		};
		const bool frame_ok = frame_valid();
		if (ended)
			break;
		checked++;
		if (frame_ok)
			valid++;
	}
}

/*
 * CAN (the receive line of a transceiver): rests high (recessive). Bits
 * have one of the standard rates. Bit stuffing keeps runs of the same
 * level to 5 bits inside a frame; frames end with at least 10 recessive
 * bits (ACK delimiter, end of frame, intermission). A UART sending text
 * breaks this with runs of 6 or more low bits (for example a space).
 */
static bool score_can(const ChannelEdges &line, double samplerate,
	Candidate &candidate)
{
	if (!idle_high(line) || (line.edges.size() < 20))
		return false;

	const vector<uint64_t> widths = line.widths();
	vector<uint64_t> sorted = widths;
	std::sort(sorted.begin(), sorted.end());
	size_t first = 0;
	while ((first < sorted.size()) && (sorted[first] < 2))
		first++;
	if (first >= sorted.size())
		return false;
	// One bit: the shortest common width (a twentieth of the pulses).
	const size_t common = std::max<size_t>(3, sorted.size() / 20);
	if (first + common > sorted.size())
		return false;
	const uint64_t shortest = sorted[first + common / 2];
	vector<uint64_t> near;
	for (const uint64_t width : sorted)
		if ((width >= 0.75 * shortest) && (width <= 1.5 * shortest))
			near.push_back(width);
	const double measured = median(near);
	if (measured < 2)
		return false;

	double rate = 0;
	for (const double standard : CanBitrates)
		if (std::fabs(samplerate / measured - standard) <= 0.03 * standard)
			rate = standard;
	if (rate == 0)
		return false;
	const double bit = samplerate / rate;

	// Runs, in bits; widths alternate levels from the first edge on.
	bool level = line.level_at(line.edges.front());
	size_t fitting = 0, low_runs = 0, low_ok = 0, high_runs = 0, high_mid = 0;
	size_t frames = 0;
	for (const uint64_t width : widths) {
		const double bits = width / bit;
		if (std::fabs(bits - std::round(bits)) <= 0.25)
			fitting++;
		const long run = std::lround(bits);
		if (!level) {
			low_runs++;
			if (run <= 5)
				low_ok++;
		} else {
			high_runs++;
			if (run >= 10)
				frames++;
			else if (run > 5)
				high_mid++;
		}
		level = !level;
	}
	frames++; // the last one ends with the range
	if (low_runs == 0)
		return false;

	const double fit = (double)fitting / widths.size();
	const double low_share = (double)low_ok / low_runs;
	const double high_share = high_runs ? 1.0 - (double)high_mid / high_runs : 1.0;
	if (low_share < 0.95)
		return false;

	// The frames must check out: other lines can have the timing (an I2C
	// data line at 93.75 kHz looks like 100 kbit/s), and the can decoder
	// checks no CRC, so decoding cannot tell them apart.
	size_t checked, valid;
	check_can_frames(line, bit, checked, valid);
	if ((valid == 0) || (valid < 0.5 * checked))
		return false;

	candidate.protocol = "can";
	candidate.score = 0.4 * fit + 0.3 * low_share + 0.3 * high_share;
	candidate.channels = {{"can_rx", line.name}};
	candidate.options["nominal_bitrate"] = (qlonglong)std::llround(rate);
	candidate.evidence = QString("bit time %1 us, %2 kbit/s; %3 of the pulses "
		"are whole bits; no low run is longer than 5 bits in %4 of them (bit "
		"stuffing); about %5 frames, %6 of %7 frames have a valid CRC")
		.arg(std::round(bit / samplerate * 1e8) / 100).arg(rate / 1000)
		.arg(percent(fit)).arg(percent(low_share)).arg(frames)
		.arg(valid).arg(checked);
	return true;
}

vector<Candidate> detect_can(const vector<ChannelEdges> &channels,
	double samplerate)
{
	vector<Candidate> result;
	for (const ChannelEdges &line : channels) {
		Candidate candidate;
		if (score_can(line, samplerate, candidate) &&
			(candidate.score >= MinimumScore))
			result.push_back(candidate);
	}
	return result;
}

vector<Candidate> detect_all(const vector<ChannelEdges> &channels,
	double samplerate)
{
	vector<Candidate> result;
	for (const auto &detect : {detect_i2c, detect_spi, detect_onewire,
		detect_can}) {
		const vector<Candidate> found = detect(channels, samplerate);
		result.insert(result.end(), found.begin(), found.end());
	}
	std::stable_sort(result.begin(), result.end(),
		[](const Candidate &a, const Candidate &b) { return a.score > b.score; });
	return result;
}

uint64_t busiest_window(const vector<uint64_t> &edges, uint64_t start,
	uint64_t end, uint64_t length)
{
	if ((end <= start) || (end - start <= length) || edges.empty())
		return start;

	// The window counts the edges in [edge, edge + length - lead).
	const uint64_t lead = length / 20;
	size_t best = 0, best_count = 0, last = 0;
	for (size_t first = 0; first < edges.size(); first++) {
		if (last < first)
			last = first;
		while ((last < edges.size()) &&
			(edges[last] < edges[first] + length - lead))
			last++;
		if (last - first > best_count) {
			best_count = last - first;
			best = first;
		}
	}

	uint64_t window = (edges[best] > start + lead) ? edges[best] - lead : start;
	return std::min(window, end - length);
}

double checked_confidence(double score, uint64_t units, uint64_t problems)
{
	if (units == 0)
		return score * 0.3;
	const double per_unit = (double)problems / units;
	const double quality = std::max(0.0, 1.0 - 2.0 * per_unit);
	// A few units say less than many.
	const double weight = std::min(1.0, units / 10.0);
	return quality * (score + (1.0 - score) * 0.5 * weight);
}

} // namespace protocoldetect
} // namespace data
} // namespace pv
