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

#ifndef RISETIME_PV_BACKEND_TRIGGER_HPP
#define RISETIME_PV_BACKEND_TRIGGER_HPP

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "channel.hpp"

namespace pv {
namespace backend {

enum class TriggerMatch {
	Zero = 1,
	One = 2,
	Rising = 3,
	Falling = 4,
	Edge = 5,
	Over = 6,
	Under = 7
};

enum class TriggerKind {
	Simple,
	Staged,
	Serial
};

struct StagedTriggerStage
{
	std::string conditions0;
	std::string conditions1;
	bool combine_with_and;
	bool invert0;
	bool invert1;
	uint32_t count;
	bool contiguous;
};

struct SerialTriggerSpec
{
	std::string start_conditions;
	std::string stop_conditions;
	std::string clock_conditions;
	unsigned int data_channel;
	unsigned int data_bits;
	std::string data_value;
};

struct TriggerSpec
{
	struct Match
	{
		std::shared_ptr<Channel> channel;
		TriggerMatch type;
	};

	typedef std::vector<Match> Stage;

	TriggerKind kind = TriggerKind::Simple;

	std::vector<Stage> stages;

	std::vector<StagedTriggerStage> staged;

	SerialTriggerSpec serial = {"", "", "", 0, 8, ""};

	bool empty() const;
};

bool valid_trigger_conditions(const std::string &conditions,
	unsigned int num_channels);

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_TRIGGER_HPP
