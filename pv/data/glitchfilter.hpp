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

#ifndef RISETIME_PV_DATA_GLITCHFILTER_HPP
#define RISETIME_PV_DATA_GLITCHFILTER_HPP

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace pv {
namespace data {

class GlitchFilter
{
public:
	GlitchFilter(unsigned int unit_size,
		const std::map<unsigned int, uint64_t> &widths);

	bool active() const;

	void process(const uint8_t *data, size_t sample_count,
		std::vector<uint8_t> &output);

	void flush(std::vector<uint8_t> &output);

private:
	struct ChannelState
	{
		unsigned int byte;
		uint8_t mask;
		uint64_t width;
		bool level;
		uint64_t pending;
	};

	unsigned int unit_size_;
	std::vector<ChannelState> channels_;
	std::vector<uint8_t> held_;
	bool started_;
};

} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_GLITCHFILTER_HPP
