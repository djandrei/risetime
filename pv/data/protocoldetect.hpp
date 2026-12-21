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

#ifndef RISETIME_PV_DATA_PROTOCOLDETECT_HPP
#define RISETIME_PV_DATA_PROTOCOLDETECT_HPP

#include <cstdint>
#include <map>
#include <vector>

#include <QString>
#include <QVariantMap>

namespace pv {
namespace data {
namespace protocoldetect {

/// The edges of one logic channel in a range of samples.
struct ChannelEdges
{
	QString name;
	bool initial = false;          ///< Level at the start of the range.
	std::vector<uint64_t> edges;   ///< Samples at which the level changes.
	uint64_t start = 0;            ///< First sample of the range.
	uint64_t end = 0;              ///< End of the range (exclusive).

	/// Level from sample t on.
	bool level_at(uint64_t t) const;
	bool final_level() const;
	/// Lengths of the complete pulses, from one edge to the next.
	std::vector<uint64_t> widths() const;
	/// True when an edge lies within distance samples of t.
	bool edge_near(uint64_t t, uint64_t distance) const;
};

/// A protocol that fits some channels, with what add_decoder needs.
struct Candidate
{
	QString protocol;  ///< The decoder id: i2c, spi, onewire_link, can.
	double score = 0;  ///< How well the signals fit, from 0 to 1.
	std::map<QString, QString> channels; ///< Decoder channel id -> channel.
	QVariantMap options;                 ///< Decoder option id -> value.
	QString evidence;                    ///< What was found, for people.
};

/// Scores below this are not reported.
extern const double MinimumScore;

std::vector<Candidate> detect_i2c(const std::vector<ChannelEdges> &channels,
	double samplerate);
std::vector<Candidate> detect_spi(const std::vector<ChannelEdges> &channels,
	double samplerate);
std::vector<Candidate> detect_onewire(const std::vector<ChannelEdges> &channels,
	double samplerate);
std::vector<Candidate> detect_can(const std::vector<ChannelEdges> &channels,
	double samplerate);

/// All of the above, best first.
std::vector<Candidate> detect_all(const std::vector<ChannelEdges> &channels,
	double samplerate);

/**
 * Where a window of length samples holds the most of edges (sorted) within
 * [start, end): its first sample. The window opens a twentieth of its
 * length before the first edge it counts, so that a decoder starts on an
 * idle line, and it stays inside the range. The start of the range when
 * the range is not longer than the window or there are no edges.
 */
uint64_t busiest_window(const std::vector<uint64_t> &edges, uint64_t start,
	uint64_t end, uint64_t length);

/**
 * The confidence of a candidate with timing score score after its decoder
 * found units bytes, words, bits or frames with problems warnings or errors
 * among its annotations: lower the more problems there are per unit (none
 * left at one problem for every two units), raised towards 1 when there
 * are none, and low when nothing was decoded.
 */
double checked_confidence(double score, uint64_t units, uint64_t problems);

} // namespace protocoldetect
} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_PROTOCOLDETECT_HPP
