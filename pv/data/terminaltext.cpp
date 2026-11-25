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

#include "terminaltext.hpp"

#include <algorithm>
#include <cstdio>

using std::string;
using std::vector;

namespace pv {
namespace data {

string render_terminal_text(vector<TerminalEvent> events)
{
	std::stable_sort(events.begin(), events.end(),
		[](const TerminalEvent &a, const TerminalEvent &b) {
			return a.sample < b.sample;
		});

	string text;
	bool after_carriage_return = false;

	for (const TerminalEvent &event : events)
		for (const uint8_t byte : event.bytes) {
			if (byte == '\n') {
				if (!after_carriage_return)
					text += '\n';
				after_carriage_return = false;
				continue;
			}

			after_carriage_return = (byte == '\r');

			if (byte == '\r')
				text += '\n';
			else if ((byte == '\t') || ((byte >= 0x20) && (byte < 0x7f)))
				text += (char)byte;
			else {
				char escaped[8];
				snprintf(escaped, sizeof(escaped), "\\x%02X", byte);
				text += escaped;
			}
		}

	return text;
}

} // namespace data
} // namespace pv
