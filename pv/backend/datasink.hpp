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

#ifndef RISETIME_PV_BACKEND_DATASINK_HPP
#define RISETIME_PV_BACKEND_DATASINK_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "channel.hpp"

namespace pv {
namespace backend {

class DataSink
{
public:
	virtual ~DataSink() = default;

	virtual void feed_header() = 0;
	virtual void feed_samplerate(uint64_t samplerate) = 0;
	virtual void feed_trigger() = 0;
	virtual void feed_frame_begin() = 0;
	virtual void feed_frame_end() = 0;
	virtual void feed_logic(const uint8_t *data, size_t data_size,
		unsigned int unit_size) = 0;
	virtual void feed_analog(
		const std::vector<std::shared_ptr<Channel>> &channels,
		const float *data, size_t num_samples) = 0;
	virtual void feed_end() = 0;
};

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_DATASINK_HPP
