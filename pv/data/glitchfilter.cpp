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

#include "glitchfilter.hpp"

#include <algorithm>

using std::map;
using std::vector;

namespace pv {
namespace data {

GlitchFilter::GlitchFilter(unsigned int unit_size,
	const map<unsigned int, uint64_t> &widths) :
	unit_size_(unit_size),
	started_(false)
{
	for (const auto &entry : widths) {
		if ((entry.second < 2) || (entry.first >= unit_size * 8))
			continue;

		channels_.push_back({entry.first / 8, (uint8_t)(1 << (entry.first % 8)),
			entry.second, false, 0});
	}
}

bool GlitchFilter::active() const
{
	return !channels_.empty();
}

void GlitchFilter::process(const uint8_t *data, size_t sample_count,
	vector<uint8_t> &output)
{
	for (size_t i = 0; i < sample_count; i++) {
		const uint8_t *const sample = data + i * unit_size_;
		held_.insert(held_.end(), sample, sample + unit_size_);
		const size_t held_count = held_.size() / unit_size_;

		for (ChannelState &channel : channels_) {
			const bool bit = (sample[channel.byte] & channel.mask) != 0;

			if (!started_) {
				channel.level = bit;
				continue;
			}

			if (bit == channel.level) {
				for (uint64_t n = 1; n <= channel.pending; n++) {
					uint8_t &target =
						held_[(held_count - 1 - n) * unit_size_ + channel.byte];
					if (channel.level)
						target |= channel.mask;
					else
						target &= ~channel.mask;
				}
				channel.pending = 0;
			} else {
				channel.pending++;
				if (channel.pending >= channel.width) {
					channel.level = bit;
					channel.pending = 0;
				}
			}
		}

		started_ = true;
	}

	uint64_t undecided = 0;
	for (const ChannelState &channel : channels_)
		undecided = std::max(undecided, channel.pending);

	const size_t decided_bytes = held_.size() - undecided * unit_size_;
	output.insert(output.end(), held_.begin(), held_.begin() + decided_bytes);
	held_.erase(held_.begin(), held_.begin() + decided_bytes);
}

void GlitchFilter::flush(vector<uint8_t> &output)
{
	output.insert(output.end(), held_.begin(), held_.end());
	held_.clear();

	for (ChannelState &channel : channels_)
		channel.pending = 0;
}

} // namespace data
} // namespace pv
