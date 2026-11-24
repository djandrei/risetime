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

#include "trigger.hpp"

namespace pv {
namespace backend {

bool valid_trigger_conditions(const std::string &conditions,
	unsigned int num_channels)
{
	if (conditions.size() != num_channels)
		return false;

	for (const char c : conditions)
		if ((c != 'X') && (c != '0') && (c != '1') && (c != 'R') &&
			(c != 'F') && (c != 'C'))
			return false;

	return true;
}

bool TriggerSpec::empty() const
{
	if (kind == TriggerKind::Staged)
		return staged.empty();

	if (kind == TriggerKind::Serial)
		return false;

	for (const Stage &stage : stages)
		if (!stage.empty())
			return false;

	return true;
}

} // namespace backend
} // namespace pv
