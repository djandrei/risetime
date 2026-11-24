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

#include "spectrum.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>

#include <fftw3.h>

using std::lock_guard;
using std::mutex;
using std::pair;
using std::vector;

namespace pv {
namespace data {
namespace spectrum {

static const double Pi = 3.14159265358979323846;
static const double MinimumDbv = -200.0;

static mutex planner_mutex;

vector<double> window_coefficients(Window window, size_t length)
{
	vector<double> w(length, 1.0);

	if (length < 2)
		return w;

	for (size_t n = 0; n < length; n++) {
		const double x = 2 * Pi * n / (length - 1);

		switch (window) {
		case Window::Rectangle:
			w[n] = 1.0;
			break;
		case Window::Hann:
			w[n] = 0.5 - 0.5 * std::cos(x);
			break;
		case Window::Hamming:
			w[n] = 0.54 - 0.46 * std::cos(x);
			break;
		case Window::Blackman:
			w[n] = 0.42 - 0.5 * std::cos(x) + 0.08 * std::cos(2 * x);
			break;
		case Window::FlatTop:
			w[n] = 0.21557895 - 0.41663158 * std::cos(x) +
				0.277263158 * std::cos(2 * x) - 0.083578947 * std::cos(3 * x) +
				0.006947368 * std::cos(4 * x);
			break;
		}
	}

	return w;
}

Spectrum compute(const float *samples, size_t length, double samplerate,
	Window window, bool ignore_dc)
{
	Spectrum result;
	result.bin_width = (length > 0) ? (samplerate / length) : 0;

	if (!samples || (length < 2))
		return result;

	const vector<double> w = window_coefficients(window, length);

	double coherent_gain = 0;
	for (const double c : w)
		coherent_gain += c;
	coherent_gain /= length;

	double *const input = fftw_alloc_real(length);
	fftw_complex *const output = fftw_alloc_complex(length / 2 + 1);

	fftw_plan plan;
	{
		lock_guard<mutex> lock(planner_mutex);
		plan = fftw_plan_dft_r2c_1d(length, input, output, FFTW_ESTIMATE);
	}

	double mean = 0;
	if (ignore_dc) {
		for (size_t n = 0; n < length; n++)
			mean += samples[n];
		mean /= length;
	}

	for (size_t n = 0; n < length; n++)
		input[n] = (samples[n] - mean) * w[n];

	fftw_execute(plan);

	const size_t bins = length / 2 + 1;
	result.rms.resize(bins);

	for (size_t k = 0; k < bins; k++) {
		const double magnitude =
			std::sqrt(output[k][0] * output[k][0] + output[k][1] * output[k][1]);
		const bool single_sided = (k == 0) || ((length % 2 == 0) && (k == bins - 1));

		result.rms[k] = single_sided ?
			(magnitude / (length * coherent_gain)) :
			(magnitude * 2 / (length * coherent_gain) / std::sqrt(2.0));
	}

	if (ignore_dc)
		result.rms[0] = 0;

	{
		lock_guard<mutex> lock(planner_mutex);
		fftw_destroy_plan(plan);
	}
	fftw_free(input);
	fftw_free(output);

	return result;
}

double to_dbv(double rms)
{
	if (rms <= 0)
		return MinimumDbv;

	return std::max(MinimumDbv, 20 * std::log10(rms));
}

vector<pair<float, float>> pair_xy(const float *x, size_t x_count,
	const float *y, size_t y_count)
{
	const size_t count = std::min(x_count, y_count);

	vector<pair<float, float>> result;
	result.reserve(count);

	for (size_t i = 0; i < count; i++)
		result.emplace_back(x[i], y[i]);

	return result;
}

} // namespace spectrum
} // namespace data
} // namespace pv
