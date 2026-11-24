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

#ifndef RISETIME_PV_BACKEND_DSL_CONVERT_HPP
#define RISETIME_PV_BACKEND_DSL_CONVERT_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

#include <pv/backend/trigger.hpp>

namespace pv {
namespace backend {
namespace dsl {

class CrossLogicConverter
{
public:
	static const unsigned int SamplesPerBlock = 64;

	CrossLogicConverter(const std::vector<unsigned int> &channel_indices,
		unsigned int unit_size);

	unsigned int unit_size() const;

	void reset();

	void convert(const uint8_t *data, size_t length,
		std::vector<uint8_t> &out);

private:
	void convert_block(const uint8_t *block, std::vector<uint8_t> &out) const;

private:
	std::vector<unsigned int> channel_indices_;
	unsigned int unit_size_;
	std::vector<uint8_t> pending_;
};

struct SimpleTriggerSetting
{
	bool enabled;
	std::vector<char> probe_codes;
};

SimpleTriggerSetting translate_simple_trigger(const TriggerSpec &spec,
	unsigned int num_probes);

} // namespace dsl
} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_DSL_CONVERT_HPP
