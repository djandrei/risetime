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

#include "softtrigger.hpp"

#include <algorithm>
#include <cctype>

using std::string;
using std::vector;

namespace pv {
namespace data {

static bool sample_bit(const uint8_t *sample, unsigned int unit_size,
	unsigned int channel)
{
	if (channel >= unit_size * 8)
		return false;

	return (sample[channel / 8] >> (channel % 8)) & 1;
}

static string lower_case(const string &text)
{
	string result = text;
	std::transform(result.begin(), result.end(), result.begin(),
		[](unsigned char c) { return std::tolower(c); });
	return result;
}

PulseTriggerEvaluator::PulseTriggerEvaluator(const PulseTrigger &trigger) :
	trigger_(trigger),
	has_previous_(false),
	previous_active_(false),
	in_pulse_(false),
	linked_ok_(false),
	pulse_length_(0)
{
}

bool PulseTriggerEvaluator::linked_states_hold(const uint8_t *sample,
	unsigned int unit_size) const
{
	for (const auto &state : trigger_.linked)
		if (sample_bit(sample, unit_size, state.first) != state.second)
			return false;

	return true;
}

bool PulseTriggerEvaluator::feed(const uint8_t *data, uint64_t sample_count,
	unsigned int unit_size, uint64_t first_sample, uint64_t &trigger_sample)
{
	for (uint64_t i = 0; i < sample_count; i++) {
		const uint8_t *const sample = data + i * unit_size;
		const bool active =
			(sample_bit(sample, unit_size, trigger_.channel) == trigger_.high);

		if (in_pulse_) {
			if (active) {
				pulse_length_++;
				linked_ok_ = linked_ok_ && linked_states_hold(sample, unit_size);
			} else {
				in_pulse_ = false;

				if (linked_ok_ && (pulse_length_ >= trigger_.min_samples) &&
					((trigger_.max_samples == 0) ||
					(pulse_length_ <= trigger_.max_samples))) {
					previous_active_ = active;
					trigger_sample = first_sample + i;
					return true;
				}
			}
		} else if (active && has_previous_ && !previous_active_) {
			in_pulse_ = true;
			pulse_length_ = 1;
			linked_ok_ = linked_states_hold(sample, unit_size);
		}

		has_previous_ = true;
		previous_active_ = active;
	}

	return false;
}

bool find_protocol_trigger(const vector<AnnotationEvent> &annotations,
	const string &pattern, uint64_t holdoff_samples, uint64_t &trigger_sample)
{
	if (pattern.empty())
		return false;

	const string wanted = lower_case(pattern);
	bool found = false;

	for (const AnnotationEvent &annotation : annotations) {
		if (annotation.start_sample < holdoff_samples)
			continue;
		if (lower_case(annotation.text).find(wanted) == string::npos)
			continue;

		if (!found || (annotation.start_sample < trigger_sample))
			trigger_sample = annotation.start_sample;
		found = true;
	}

	return found;
}

} // namespace data
} // namespace pv
