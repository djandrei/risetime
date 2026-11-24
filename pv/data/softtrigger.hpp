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

#ifndef RISETIME_PV_DATA_SOFTTRIGGER_HPP
#define RISETIME_PV_DATA_SOFTTRIGGER_HPP

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pv {
namespace data {

struct PulseTrigger
{
	unsigned int channel = 0;
	bool high = true;
	uint64_t min_samples = 0;
	uint64_t max_samples = 0;
	std::vector<std::pair<unsigned int, bool>> linked;
};

class PulseTriggerEvaluator
{
public:
	explicit PulseTriggerEvaluator(const PulseTrigger &trigger);

	bool feed(const uint8_t *data, uint64_t sample_count,
		unsigned int unit_size, uint64_t first_sample,
		uint64_t &trigger_sample);

private:
	bool linked_states_hold(const uint8_t *sample, unsigned int unit_size) const;

private:
	PulseTrigger trigger_;
	bool has_previous_;
	bool previous_active_;
	bool in_pulse_;
	bool linked_ok_;
	uint64_t pulse_length_;
};

struct AnnotationEvent
{
	uint64_t start_sample;
	std::string text;
};

bool find_protocol_trigger(const std::vector<AnnotationEvent> &annotations,
	const std::string &pattern, uint64_t holdoff_samples,
	uint64_t &trigger_sample);

} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_SOFTTRIGGER_HPP
