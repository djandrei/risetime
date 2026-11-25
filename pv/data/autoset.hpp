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

#ifndef RISETIME_PV_DATA_AUTOSET_HPP
#define RISETIME_PV_DATA_AUTOSET_HPP

#include <cstdint>
#include <vector>

namespace pv {
namespace data {
namespace autoset {

extern const int VerticalDivisions;
extern const int HorizontalDivisions;

uint64_t choose_vdiv(const std::vector<uint64_t> &vdivs, double peak_to_peak,
	double units_per_volt);

uint64_t choose_timebase(double period_seconds, uint64_t minimum_ns,
	uint64_t maximum_ns);

} // namespace autoset
} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_AUTOSET_HPP
