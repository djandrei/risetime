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

} // namespace dsl
} // namespace backend
} // namespace pv
