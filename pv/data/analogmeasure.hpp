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

#ifndef RISETIME_PV_DATA_ANALOGMEASURE_HPP
#define RISETIME_PV_DATA_ANALOGMEASURE_HPP

#include <cstddef>
#include <cstdint>

#include <QString>

namespace pv {
namespace data {
namespace analogmeasure {

struct Measurements
{
	bool valid;
	bool has_levels;
	bool has_period;
	/// The signal repeats with one period: at least 4 periods between
	/// rising edges, nearly all within 5 % (or 2 samples) of the median,
	/// with a standard deviation within 5 % of their mean (or 1 sample).
	/// period and frequency are an average either way.
	bool periodic;
	bool has_rise_time;
	bool has_fall_time;

	double v_max;
	double v_min;
	double v_peak_to_peak;
	double v_rms;
	double v_mean;
	double v_high;
	double v_low;
	double v_amplitude;
	double positive_overshoot;
	double negative_overshoot;

	double period;
	double frequency;
	double positive_width;
	double negative_width;
	double positive_duty;
	double negative_duty;
	uint64_t pulse_count;
	double rise_time;
	double fall_time;
	double burst_width;
};

Measurements measure(const float *samples, size_t count, double samplerate);

struct UnitMapping
{
	bool enabled = false;
	double input_min = 0;
	double input_max = 1;
	double output_min = 0;
	double output_max = 1;
	QString unit = "V";

	double map(double value) const;
	double map_difference(double difference) const;
	QString unit_name() const;
};

} // namespace analogmeasure
} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_ANALOGMEASURE_HPP
