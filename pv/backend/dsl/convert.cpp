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

#include "convert.hpp"

#include <cassert>
#include <cstring>

#include <pv/backend/error.hpp>

using std::vector;

namespace pv {
namespace backend {
namespace dsl {

CrossLogicConverter::CrossLogicConverter(
	const vector<unsigned int> &channel_indices, unsigned int unit_size) :
	channel_indices_(channel_indices),
	unit_size_(unit_size)
{
	assert(unit_size_ > 0);
	assert(unit_size_ <= 8);

	for (const unsigned int index : channel_indices_) {
		(void)index;
		assert(index < unit_size_ * 8);
	}
}

unsigned int CrossLogicConverter::unit_size() const
{
	return unit_size_;
}

void CrossLogicConverter::reset()
{
	pending_.clear();
}

void CrossLogicConverter::convert(const uint8_t *data, size_t length,
	vector<uint8_t> &out)
{
	const size_t block_size = channel_indices_.size() * 8;
	if (block_size == 0)
		return;

	if (!pending_.empty()) {
		const size_t missing = block_size - pending_.size();
		const size_t take = (length < missing) ? length : missing;

		pending_.insert(pending_.end(), data, data + take);
		data += take;
		length -= take;

		if (pending_.size() < block_size)
			return;

		convert_block(pending_.data(), out);
		pending_.clear();
	}

	while (length >= block_size) {
		convert_block(data, out);
		data += block_size;
		length -= block_size;
	}

	pending_.insert(pending_.end(), data, data + length);
}

void CrossLogicConverter::convert_block(const uint8_t *block,
	vector<uint8_t> &out) const
{
	uint64_t samples[SamplesPerBlock];
	memset(samples, 0, sizeof(samples));

	for (size_t ch = 0; ch < channel_indices_.size(); ch++) {
		const uint8_t *const bytes = block + ch * 8;
		const uint64_t bit = UINT64_C(1) << channel_indices_[ch];

		for (unsigned int i = 0; i < SamplesPerBlock; i++)
			if (bytes[i / 8] & (1 << (i % 8)))
				samples[i] |= bit;
	}

	const size_t offset = out.size();
	out.resize(offset + SamplesPerBlock * unit_size_);
	uint8_t *dest = out.data() + offset;

	for (unsigned int i = 0; i < SamplesPerBlock; i++) {
		for (unsigned int b = 0; b < unit_size_; b++)
			*dest++ = (samples[i] >> (b * 8)) & 0xff;
	}
}

static const unsigned int ScopeVerticalDivisions = 10;

AnalogScale scope_scale(unsigned int hw_offset, uint64_t vdiv_millivolts,
	uint64_t probe_factor, unsigned int ref_min, unsigned int ref_max)
{
	const double range = (ref_max > ref_min) ? (double)(ref_max - ref_min) : 254.0;

	return {(double)hw_offset, vdiv_millivolts * (double)probe_factor *
		ScopeVerticalDivisions / range / 1000.0, 0.0};
}

AnalogScale acquisition_scale(unsigned int hw_offset, unsigned int bits,
	double map_min, double map_max)
{
	const unsigned int sample_bits = ((bits >= 2) && (bits <= 16)) ? bits : 8;
	const double counts = (double)((1u << sample_bits) - 1);

	return {(double)hw_offset, (map_max - map_min) / counts,
		(map_max + map_min) / 2.0};
}

void convert_analog_samples(const uint8_t *raw, size_t num_samples,
	const vector<AnalogScale> &scales, vector<float> &out)
{
	const size_t channels = scales.size();

	out.resize(num_samples * channels);

	for (size_t i = 0; i < num_samples; i++)
		for (size_t ch = 0; ch < channels; ch++) {
			const AnalogScale &scale = scales[ch];
			out[i * channels + ch] = (float)(scale.zero_value +
				(scale.zero_count - raw[i * channels + ch]) *
				scale.units_per_count);
		}
}

SimpleTriggerSetting translate_simple_trigger(const TriggerSpec &spec,
	unsigned int num_probes)
{
	SimpleTriggerSetting setting;
	setting.enabled = false;
	setting.probe_codes.assign(num_probes, 'X');

	bool stage_used = false;
	for (const TriggerSpec::Stage &stage : spec.stages) {
		if (stage.empty())
			continue;

		if (stage_used)
			throw Error("The device supports only one simple trigger stage");
		stage_used = true;

		for (const TriggerSpec::Match &match : stage) {
			assert(match.channel);

			const unsigned int index = match.channel->index();
			if (index >= num_probes)
				throw Error("Trigger channel is not a channel of the device");

			char code;
			switch (match.type) {
			case TriggerMatch::Zero: code = '0'; break;
			case TriggerMatch::One: code = '1'; break;
			case TriggerMatch::Rising: code = 'R'; break;
			case TriggerMatch::Falling: code = 'F'; break;
			case TriggerMatch::Edge: code = 'C'; break;
			default:
				throw Error("Trigger type is not supported by the device");
			}

			setting.probe_codes[index] = code;
			setting.enabled = true;
		}
	}

	return setting;
}

static const unsigned int AdvancedTriggerProbes = 16;
static const unsigned int SerialDataStage = 3;

std::string format_trigger_conditions(const std::string &conditions)
{
	std::string result;

	for (size_t i = conditions.size(); i > 0; i--) {
		if (!result.empty())
			result += ' ';
		result += conditions[i - 1];
	}

	return result;
}

static std::string checked_conditions(const std::string &conditions,
	unsigned int num_probes)
{
	const std::string padded = conditions.empty() ?
		std::string(num_probes, 'X') : conditions;

	if (!valid_trigger_conditions(padded, num_probes))
		throw Error("Trigger conditions must give one of X, 0, 1, R, F or C "
			"for each of the " + std::to_string(num_probes) + " channels");

	return format_trigger_conditions(padded);
}

TriggerProgram translate_advanced_trigger(const TriggerSpec &spec,
	unsigned int num_probes)
{
	if (num_probes != AdvancedTriggerProbes)
		throw Error("Advanced triggers need a 16 channel device");

	TriggerProgram program;
	const std::string dont_care =
		format_trigger_conditions(std::string(num_probes, 'X'));

	if (spec.kind == TriggerKind::Staged) {
		if (spec.staged.empty() || (spec.staged.size() > 16))
			throw Error("A stage trigger needs between 1 and 16 stages");

		program.mode = 1;
		program.stage_setting = spec.staged.size() - 1;

		for (size_t i = 0; i < spec.staged.size(); i++) {
			const StagedTriggerStage &stage = spec.staged[i];

			program.values.push_back({(unsigned int)i, num_probes,
				checked_conditions(stage.conditions0, num_probes),
				checked_conditions(stage.conditions1, num_probes)});
			program.logic.push_back({(unsigned int)i, (unsigned char)(
				((stage.contiguous ? 1 : 0) << 1) +
				(stage.combine_with_and ? 1 : 0))});
			program.invert.push_back({(unsigned int)i,
				(unsigned char)(stage.invert0 ? 1 : 0),
				(unsigned char)(stage.invert1 ? 1 : 0)});
			program.counts.push_back({(unsigned int)i, stage.count, 0});
		}

		return program;
	}

	if (spec.kind == TriggerKind::Serial) {
		const SerialTriggerSpec &serial = spec.serial;

		if (serial.data_channel >= num_probes)
			throw Error("The serial trigger data channel does not exist");
		if ((serial.data_bits < 1) || (serial.data_bits > 16))
			throw Error("The serial trigger needs between 1 and 16 data bits");

		std::string data_value = serial.data_value;
		if (data_value.empty())
			data_value = std::string(num_probes, 'X');
		for (const char c : data_value)
			if ((c != 'X') && (c != '0') && (c != '1'))
				throw Error("The serial trigger data value may only contain "
					"X, 0 and 1");
		if (data_value.size() != num_probes)
			throw Error("The serial trigger data value needs " +
				std::to_string(num_probes) + " characters");

		std::string channel_mask(num_probes, 'X');
		channel_mask[serial.data_channel] = '0';

		program.mode = 2;
		program.stage_setting = 0;
		program.values.push_back({0, num_probes,
			checked_conditions(serial.start_conditions, num_probes),
			checked_conditions(serial.stop_conditions, num_probes)});
		program.values.push_back({1, num_probes,
			checked_conditions(serial.clock_conditions, num_probes), dont_care});
		program.values.push_back({2, num_probes,
			format_trigger_conditions(channel_mask), dont_care});
		program.values.push_back({SerialDataStage, num_probes,
			format_trigger_conditions(data_value), dont_care});
		program.logic.push_back({0, 0});
		program.invert.push_back({0, 0, 0});
		program.counts.push_back({1, 1, 0});
		program.counts.push_back({3, serial.data_bits - 1, 0});

		return program;
	}

	throw Error("Not an advanced trigger");
}

} // namespace dsl
} // namespace backend
} // namespace pv
