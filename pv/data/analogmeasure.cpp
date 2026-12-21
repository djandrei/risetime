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

#include "analogmeasure.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using std::vector;

namespace pv {
namespace data {
namespace analogmeasure {

static const int HistogramBins = 256;
static const double HysteresisFraction = 0.1;
static const double LowerReference = 0.1;
static const double UpperReference = 0.9;

double UnitMapping::map(double value) const
{
	if (!enabled || (input_max == input_min))
		return value;

	return output_min + (value - input_min) / (input_max - input_min) *
		(output_max - output_min);
}

double UnitMapping::map_difference(double difference) const
{
	if (!enabled || (input_max == input_min))
		return difference;

	return difference / (input_max - input_min) * (output_max - output_min);
}

QString UnitMapping::unit_name() const
{
	return enabled ? unit : QString("V");
}

static double crossing_position(const float *samples, size_t index,
	double level)
{
	const double before = samples[index - 1];
	const double after = samples[index];

	if (after == before)
		return index;

	return (index - 1) + (level - before) / (after - before);
}

/**
 * True when the gaps between the rising edges repeat: at least 4, nearly
 * all within 5 % (or 2 samples) of their median, with a standard deviation
 * within 5 % of their mean (or 1 sample, which sampling alone causes): the
 * rule the automation's logic measurements use.
 */
static bool steady_periods(const vector<double> &rising_edges)
{
	vector<double> periods;
	for (size_t i = 1; i < rising_edges.size(); i++)
		periods.push_back(rising_edges[i] - rising_edges[i - 1]);
	if (periods.size() < 4)
		return false;

	vector<double> sorted = periods;
	std::sort(sorted.begin(), sorted.end());
	const double median = sorted[sorted.size() / 2];
	const double tolerance = std::max(2.0, 0.05 * median);
	size_t matching = 0;
	double sum = 0, squares = 0;
	for (const double period : periods) {
		if (std::fabs(period - median) <= tolerance)
			matching++;
		sum += period;
		squares += period * period;
	}
	if (matching < 0.9 * periods.size())
		return false;

	const double mean = sum / periods.size();
	const double deviation = std::sqrt(std::max(0.0,
		squares / periods.size() - mean * mean));
	return deviation <= std::max(0.05 * mean, 1.0);
}

Measurements measure(const float *samples, size_t count, double samplerate)
{
	Measurements m = Measurements();

	if (!samples || (count == 0) || (samplerate <= 0))
		return m;

	double v_min = samples[0], v_max = samples[0];
	double sum = 0, sum_squares = 0;

	for (size_t i = 0; i < count; i++) {
		const double v = samples[i];
		v_min = std::min(v_min, v);
		v_max = std::max(v_max, v);
		sum += v;
		sum_squares += v * v;
	}

	m.valid = true;
	m.v_max = v_max;
	m.v_min = v_min;
	m.v_peak_to_peak = v_max - v_min;
	m.v_mean = sum / count;
	m.v_rms = std::sqrt(sum_squares / count);

	if (m.v_peak_to_peak <= 0)
		return m;

	vector<uint64_t> histogram(HistogramBins, 0);
	vector<double> bin_sums(HistogramBins, 0);
	const double bin_width = m.v_peak_to_peak / HistogramBins;
	for (size_t i = 0; i < count; i++) {
		const int bin = std::min((int)((samples[i] - v_min) / bin_width),
			HistogramBins - 1);
		histogram[bin]++;
		bin_sums[bin] += samples[i];
	}

	int low_bin = 0, high_bin = HistogramBins - 1;
	for (int i = 0; i < HistogramBins / 2; i++)
		if (histogram[i] > histogram[low_bin])
			low_bin = i;
	for (int i = HistogramBins - 1; i >= HistogramBins / 2; i--)
		if (histogram[i] > histogram[high_bin])
			high_bin = i;

	m.v_low = bin_sums[low_bin] / histogram[low_bin];
	m.v_high = bin_sums[high_bin] / histogram[high_bin];
	m.v_amplitude = m.v_high - m.v_low;
	m.has_levels = (m.v_amplitude > 0);

	if (!m.has_levels)
		return m;

	m.positive_overshoot =
		std::max(0.0, (v_max - m.v_high) / m.v_amplitude * 100.0);
	m.negative_overshoot =
		std::max(0.0, (m.v_low - v_min) / m.v_amplitude * 100.0);

	const double middle = (m.v_high + m.v_low) / 2;
	const double hysteresis = m.v_amplitude * HysteresisFraction;
	const double lower_level = m.v_low + m.v_amplitude * LowerReference;
	const double upper_level = m.v_low + m.v_amplitude * UpperReference;

	vector<double> rising_edges, falling_edges;
	double rise_sum = 0, fall_sum = 0;
	uint64_t rise_count = 0, fall_count = 0;

	int state = -1;
	if (samples[0] > middle + hysteresis)
		state = 1;
	else if (samples[0] < middle - hysteresis)
		state = 0;

	double last_middle_up = -1, last_middle_down = -1;
	double rise_start = -1, fall_start = -1;

	for (size_t i = 1; i < count; i++) {
		const double before = samples[i - 1];
		const double after = samples[i];

		if ((before < lower_level) && (after >= lower_level))
			rise_start = crossing_position(samples, i, lower_level);
		if ((before < upper_level) && (after >= upper_level) && (rise_start >= 0)) {
			rise_sum += crossing_position(samples, i, upper_level) - rise_start;
			rise_count++;
			rise_start = -1;
		}

		if ((before > upper_level) && (after <= upper_level))
			fall_start = crossing_position(samples, i, upper_level);
		if ((before > lower_level) && (after <= lower_level) && (fall_start >= 0)) {
			fall_sum += crossing_position(samples, i, lower_level) - fall_start;
			fall_count++;
			fall_start = -1;
		}

		if ((before < middle) && (after >= middle))
			last_middle_up = crossing_position(samples, i, middle);
		if ((before > middle) && (after <= middle))
			last_middle_down = crossing_position(samples, i, middle);

		if ((state != 1) && (after > middle + hysteresis)) {
			if (state == 0)
				rising_edges.push_back((last_middle_up >= 0) ? last_middle_up : i);
			state = 1;
		} else if ((state != 0) && (after < middle - hysteresis)) {
			if (state == 1)
				falling_edges.push_back(
					(last_middle_down >= 0) ? last_middle_down : i);
			state = 0;
		}
	}

	if (rise_count > 0) {
		m.has_rise_time = true;
		m.rise_time = rise_sum / rise_count / samplerate;
	}

	if (fall_count > 0) {
		m.has_fall_time = true;
		m.fall_time = fall_sum / fall_count / samplerate;
	}

	uint64_t pulses = 0;
	double high_time = 0;
	size_t falling_index = 0;
	for (const double rising : rising_edges) {
		while ((falling_index < falling_edges.size()) &&
			(falling_edges[falling_index] <= rising))
			falling_index++;
		if (falling_index >= falling_edges.size())
			break;

		high_time += falling_edges[falling_index] - rising;
		pulses++;
	}
	m.pulse_count = pulses;

	if (!rising_edges.empty() || !falling_edges.empty()) {
		double first_edge = count, last_edge = 0;
		for (const double e : rising_edges) {
			first_edge = std::min(first_edge, e);
			last_edge = std::max(last_edge, e);
		}
		for (const double e : falling_edges) {
			first_edge = std::min(first_edge, e);
			last_edge = std::max(last_edge, e);
		}
		m.burst_width = (last_edge - first_edge) / samplerate;
	}

	if (rising_edges.size() >= 2) {
		const double period_samples =
			(rising_edges.back() - rising_edges.front()) / (rising_edges.size() - 1);

		if (period_samples > 0) {
			m.has_period = true;
			m.period = period_samples / samplerate;
			m.frequency = samplerate / period_samples;
			m.periodic = steady_periods(rising_edges);

			if (pulses > 0) {
				m.positive_width = high_time / pulses / samplerate;
				m.negative_width = m.period - m.positive_width;
				m.positive_duty = m.positive_width / m.period * 100.0;
				m.negative_duty = 100.0 - m.positive_duty;
			}
		}
	}

	return m;
}

} // namespace analogmeasure
} // namespace data
} // namespace pv
