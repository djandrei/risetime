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

#include "autoset.hpp"

#include <algorithm>

using std::vector;

namespace pv {
namespace data {
namespace autoset {

const int VerticalDivisions = 10;
const int HorizontalDivisions = 10;

static const double UsedHeight = 0.6;
static const double PeriodsShown = 3.0;

uint64_t choose_vdiv(const vector<uint64_t> &vdivs, double peak_to_peak,
	double units_per_volt)
{
	if (vdivs.empty())
		return 0;

	vector<uint64_t> sorted = vdivs;
	std::sort(sorted.begin(), sorted.end());

	for (const uint64_t vdiv : sorted)
		if (vdiv * VerticalDivisions * UsedHeight >= peak_to_peak * units_per_volt)
			return vdiv;

	return sorted.back();
}

uint64_t choose_timebase(double period_seconds, uint64_t minimum_ns,
	uint64_t maximum_ns)
{
	const double wanted_ns =
		period_seconds * 1e9 * PeriodsShown / HorizontalDivisions;

	uint64_t decade = 1;
	uint64_t best = minimum_ns;

	while (decade <= maximum_ns) {
		for (const uint64_t step : {1, 2, 5}) {
			const uint64_t candidate = decade * step;
			if ((candidate < minimum_ns) || (candidate > maximum_ns))
				continue;
			best = candidate;
			if (candidate >= wanted_ns)
				return candidate;
		}
		if (decade > maximum_ns / 10)
			break;
		decade *= 10;
	}

	return best;
}

} // namespace autoset
} // namespace data
} // namespace pv
