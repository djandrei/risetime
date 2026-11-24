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
#include <string>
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

struct AnalogScale
{
	double zero_count;
	double units_per_count;
	double zero_value;
};

AnalogScale scope_scale(unsigned int hw_offset, uint64_t vdiv_millivolts,
	uint64_t probe_factor, unsigned int ref_min, unsigned int ref_max);

AnalogScale acquisition_scale(unsigned int hw_offset, unsigned int bits,
	double map_min, double map_max);

void convert_analog_samples(const uint8_t *raw, size_t num_samples,
	const std::vector<AnalogScale> &scales, std::vector<float> &out);

struct SimpleTriggerSetting
{
	bool enabled;
	std::vector<char> probe_codes;
};

SimpleTriggerSetting translate_simple_trigger(const TriggerSpec &spec,
	unsigned int num_probes);

struct TriggerProgram
{
	struct StageValue
	{
		unsigned int stage;
		unsigned int probes;
		std::string trigger0;
		std::string trigger1;
	};

	struct StageLogic
	{
		unsigned int stage;
		unsigned char logic;
	};

	struct StageInvert
	{
		unsigned int stage;
		unsigned char invert0;
		unsigned char invert1;
	};

	struct StageCount
	{
		unsigned int stage;
		uint32_t count0;
		uint32_t count1;
	};

	int mode;
	unsigned int stage_setting;
	std::vector<StageValue> values;
	std::vector<StageLogic> logic;
	std::vector<StageInvert> invert;
	std::vector<StageCount> counts;
};

std::string format_trigger_conditions(const std::string &conditions);

TriggerProgram translate_advanced_trigger(const TriggerSpec &spec,
	unsigned int num_probes);

} // namespace dsl
} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_DSL_CONVERT_HPP
