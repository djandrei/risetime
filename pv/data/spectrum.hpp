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

#ifndef RISETIME_PV_DATA_SPECTRUM_HPP
#define RISETIME_PV_DATA_SPECTRUM_HPP

#include <cstddef>
#include <utility>
#include <vector>

namespace pv {
namespace data {
namespace spectrum {

enum class Window {
	Rectangle,
	Hann,
	Hamming,
	Blackman,
	FlatTop
};

struct Spectrum
{
	std::vector<double> rms;
	double bin_width;
};

std::vector<double> window_coefficients(Window window, size_t length);

Spectrum compute(const float *samples, size_t length, double samplerate,
	Window window, bool ignore_dc);

double to_dbv(double rms);

std::vector<std::pair<float, float>> pair_xy(const float *x, size_t x_count,
	const float *y, size_t y_count);

} // namespace spectrum
} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_SPECTRUM_HPP
