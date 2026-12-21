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

#include <cmath>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <pv/data/analogmeasure.hpp>
#include <pv/data/autoset.hpp>

using std::vector;

using namespace pv::data::analogmeasure;

namespace {

const double Pi = 3.14159265358979323846;

vector<float> trapezoid(size_t count, size_t period, size_t rise, size_t high,
	size_t fall, float low_level, float high_level, size_t start = 0)
{
	vector<float> samples(count, low_level);

	for (size_t i = start; i < count; i++) {
		const size_t phase = (i - start) % period;
		float value;

		if (phase < rise)
			value = low_level + (high_level - low_level) * phase / rise;
		else if (phase < rise + high)
			value = high_level;
		else if (phase < rise + high + fall)
			value = high_level - (high_level - low_level) *
				(phase - rise - high) / fall;
		else
			value = low_level;

		samples[i] = value;
	}

	return samples;
}

}

BOOST_AUTO_TEST_SUITE(AnalogMeasureTest)

BOOST_AUTO_TEST_CASE(Empty)
{
	BOOST_CHECK(!measure(nullptr, 0, 1000).valid);

	const vector<float> one = {1.5f};
	const Measurements m = measure(one.data(), one.size(), 1000);
	BOOST_CHECK(m.valid);
	BOOST_CHECK(!m.has_levels);
	BOOST_CHECK(!m.has_period);
	BOOST_CHECK_CLOSE(m.v_max, 1.5, 1e-6);
	BOOST_CHECK_CLOSE(m.v_mean, 1.5, 1e-6);
}

BOOST_AUTO_TEST_CASE(Constant)
{
	const vector<float> samples(1000, -2.0f);
	const Measurements m = measure(samples.data(), samples.size(), 1000);

	BOOST_CHECK(m.valid);
	BOOST_CHECK(!m.has_levels);
	BOOST_CHECK(!m.has_period);
	BOOST_CHECK_CLOSE(m.v_max, -2.0, 1e-6);
	BOOST_CHECK_CLOSE(m.v_min, -2.0, 1e-6);
	BOOST_CHECK_SMALL(m.v_peak_to_peak, 1e-9);
	BOOST_CHECK_CLOSE(m.v_rms, 2.0, 1e-6);
	BOOST_CHECK_EQUAL(m.pulse_count, 0u);
}

BOOST_AUTO_TEST_CASE(Sine)
{
	const double samplerate = 1000000;
	const double frequency = 1000;
	const double amplitude = 2.5;
	const double offset = 0.5;

	vector<float> samples(20000);
	for (size_t i = 0; i < samples.size(); i++)
		samples[i] = offset + amplitude * std::sin(2 * Pi * frequency * i / samplerate);

	const Measurements m = measure(samples.data(), samples.size(), samplerate);

	BOOST_REQUIRE(m.valid);
	BOOST_REQUIRE(m.has_period);
	BOOST_CHECK(m.periodic);
	BOOST_CHECK_CLOSE(m.v_max, offset + amplitude, 0.01);
	BOOST_CHECK_CLOSE(m.v_min, offset - amplitude, 0.01);
	BOOST_CHECK_CLOSE(m.v_peak_to_peak, 2 * amplitude, 0.01);
	BOOST_CHECK_CLOSE(m.v_mean, offset, 0.1);
	BOOST_CHECK_CLOSE(m.v_rms,
		std::sqrt(offset * offset + amplitude * amplitude / 2), 0.1);
	BOOST_CHECK_CLOSE(m.frequency, frequency, 0.01);
	BOOST_CHECK_CLOSE(m.period, 1 / frequency, 0.01);
	BOOST_CHECK_CLOSE(m.positive_duty, 50.0, 1.0);
	BOOST_CHECK_CLOSE(m.negative_duty, 50.0, 1.0);
	BOOST_CHECK_EQUAL(m.pulse_count, 19u);
}

BOOST_AUTO_TEST_CASE(SquareWithEdges)
{
	const double samplerate = 1000000;
	const vector<float> samples =
		trapezoid(100000, 1000, 100, 300, 50, 0.0f, 3.3f, 137);

	const Measurements m = measure(samples.data(), samples.size(), samplerate);

	BOOST_REQUIRE(m.valid);
	BOOST_REQUIRE(m.has_levels);
	BOOST_REQUIRE(m.has_period);
	BOOST_CHECK(m.periodic);
	BOOST_REQUIRE(m.has_rise_time);
	BOOST_REQUIRE(m.has_fall_time);

	BOOST_CHECK_CLOSE(m.v_high, 3.3, 1.0);
	BOOST_CHECK_SMALL(m.v_low, 0.02);
	BOOST_CHECK_CLOSE(m.v_amplitude, 3.3, 1.0);
	BOOST_CHECK_CLOSE(m.period, 1e-3, 0.01);
	BOOST_CHECK_CLOSE(m.frequency, 1000.0, 0.01);

	BOOST_CHECK_CLOSE(m.rise_time, 80e-6, 2.0);
	BOOST_CHECK_CLOSE(m.fall_time, 40e-6, 2.0);

	BOOST_CHECK_CLOSE(m.positive_width, 375e-6, 1.0);
	BOOST_CHECK_CLOSE(m.negative_width, 625e-6, 1.0);
	BOOST_CHECK_CLOSE(m.positive_duty, 37.5, 1.0);
	BOOST_CHECK_CLOSE(m.negative_duty, 62.5, 1.0);

	BOOST_CHECK_SMALL(m.positive_overshoot, 0.5);
	BOOST_CHECK_SMALL(m.negative_overshoot, 0.5);
	BOOST_CHECK_EQUAL(m.pulse_count, 100u);
}

BOOST_AUTO_TEST_CASE(PulseTrainDuty)
{
	const double samplerate = 100000;
	const vector<float> samples = trapezoid(50000, 500, 1, 99, 1, -1.0f, 1.0f);

	const Measurements m = measure(samples.data(), samples.size(), samplerate);

	BOOST_REQUIRE(m.has_period);
	BOOST_CHECK_CLOSE(m.period, 5e-3, 0.01);
	BOOST_CHECK_CLOSE(m.positive_duty, 20.0, 1.0);
	BOOST_CHECK_CLOSE(m.negative_duty, 80.0, 1.0);
	BOOST_CHECK_CLOSE(m.v_low, -1.0, 1.0);
	BOOST_CHECK_CLOSE(m.v_high, 1.0, 1.0);
	BOOST_CHECK_CLOSE(m.v_mean, -0.6, 1.0);
}

BOOST_AUTO_TEST_CASE(IrregularPulses)
{
	// Pulses whose periods vary from 300 to 1700 samples: rising edges
	// give an average period, but the signal does not repeat.
	const double samplerate = 1000000;
	vector<float> samples(100000, 0.0f);
	size_t start = 100;
	for (size_t n = 0; start + 2000 < samples.size(); n++) {
		const size_t period = 300 + (n * 7919) % 1400;
		for (size_t i = start; i < start + period / 2; i++)
			samples[i] = 3.3f;
		start += period;
	}

	const Measurements m = measure(samples.data(), samples.size(), samplerate);

	BOOST_REQUIRE(m.valid);
	BOOST_CHECK(m.has_period);
	BOOST_CHECK(!m.periodic);
}

BOOST_AUTO_TEST_CASE(Burst)
{
	const double samplerate = 1000000;
	vector<float> samples(100000, 0.0f);

	for (size_t i = 20000; i < 30000; i++)
		samples[i] = (((i - 20000) / 500) % 2 == 0) ? 5.0f : 0.0f;

	const Measurements m = measure(samples.data(), samples.size(), samplerate);

	BOOST_REQUIRE(m.valid);
	BOOST_REQUIRE(m.has_period);
	BOOST_CHECK_EQUAL(m.pulse_count, 10u);
	BOOST_CHECK_CLOSE(m.period, 1e-3, 0.5);
	BOOST_CHECK_CLOSE(m.burst_width, 9.5e-3, 0.5);
	BOOST_CHECK_CLOSE(m.positive_width, 0.5e-3, 0.5);
}

BOOST_AUTO_TEST_CASE(Overshoot)
{
	const double samplerate = 1000000;
	vector<float> samples(40000);

	for (size_t i = 0; i < samples.size(); i++) {
		const size_t phase = i % 2000;
		float value = (phase < 1000) ? 1.0f : 0.0f;
		if (phase < 20)
			value = 1.2f;
		if ((phase >= 1000) && (phase < 1020))
			value = -0.1f;
		samples[i] = value;
	}

	const Measurements m = measure(samples.data(), samples.size(), samplerate);

	BOOST_REQUIRE(m.has_levels);
	BOOST_CHECK_CLOSE(m.v_high, 1.0, 1.0);
	BOOST_CHECK_SMALL(m.v_low, 0.01);
	BOOST_CHECK_CLOSE(m.v_max, 1.2, 0.01);
	BOOST_CHECK_CLOSE(m.v_min, -0.1, 0.01);
	BOOST_CHECK_CLOSE(m.positive_overshoot, 20.0, 3.0);
	BOOST_CHECK_CLOSE(m.negative_overshoot, 10.0, 6.0);
	BOOST_CHECK_CLOSE(m.frequency, 500.0, 0.1);
}

BOOST_AUTO_TEST_CASE(SingleEdge)
{
	vector<float> samples(1000, 0.0f);
	for (size_t i = 500; i < samples.size(); i++)
		samples[i] = 1.0f;

	const Measurements m = measure(samples.data(), samples.size(), 1000);

	BOOST_REQUIRE(m.has_levels);
	BOOST_CHECK(!m.has_period);
	BOOST_CHECK(m.has_rise_time);
	BOOST_CHECK(!m.has_fall_time);
	BOOST_CHECK_EQUAL(m.pulse_count, 0u);
}

BOOST_AUTO_TEST_CASE(UnitMappingValues)
{
	UnitMapping mapping;
	BOOST_CHECK_CLOSE(mapping.map(1.25), 1.25, 1e-9);
	BOOST_CHECK(mapping.unit_name() == "V");

	mapping.enabled = true;
	mapping.input_min = 0;
	mapping.input_max = 5;
	mapping.output_min = -50;
	mapping.output_max = 150;
	mapping.unit = "degC";

	BOOST_CHECK_CLOSE(mapping.map(0), -50.0, 1e-9);
	BOOST_CHECK_CLOSE(mapping.map(5), 150.0, 1e-9);
	BOOST_CHECK_CLOSE(mapping.map(2.5), 50.0, 1e-9);
	BOOST_CHECK_CLOSE(mapping.map_difference(1), 40.0, 1e-9);
	BOOST_CHECK(mapping.unit_name() == "degC");

	mapping.input_max = 0;
	BOOST_CHECK_CLOSE(mapping.map(3), 3.0, 1e-9);
}

BOOST_AUTO_TEST_CASE(AutoSetChoices)
{
	using pv::data::autoset::choose_timebase;
	using pv::data::autoset::choose_vdiv;

	const std::vector<uint64_t> vdivs = {2000, 10, 20, 50, 100, 200, 500, 1000};

	BOOST_CHECK_EQUAL(choose_vdiv(vdivs, 3.0, 1000), 500u);
	BOOST_CHECK_EQUAL(choose_vdiv(vdivs, 3.01, 1000), 1000u);
	BOOST_CHECK_EQUAL(choose_vdiv(vdivs, 0.001, 1000), 10u);
	BOOST_CHECK_EQUAL(choose_vdiv(vdivs, 500.0, 1000), 2000u);
	BOOST_CHECK_EQUAL(choose_vdiv(vdivs, 0.0, 1000), 10u);
	BOOST_CHECK_EQUAL(choose_vdiv({}, 1.0, 1000), 0u);
	BOOST_CHECK_EQUAL(choose_vdiv(vdivs, 3000.0, 1), 500u);

	BOOST_CHECK_EQUAL(choose_timebase(1e-3, 10, 1000000000), 500000u);
	BOOST_CHECK_EQUAL(choose_timebase(1e-6, 10, 1000000000), 500u);
	BOOST_CHECK_EQUAL(choose_timebase(3.4e-6, 10, 1000000000), 2000u);
	BOOST_CHECK_EQUAL(choose_timebase(1e-12, 10, 1000000000), 10u);
	BOOST_CHECK_EQUAL(choose_timebase(100.0, 10, 1000000000), 1000000000u);
	BOOST_CHECK_EQUAL(choose_timebase(1e-3, 5000, 100000), 100000u);
}

BOOST_AUTO_TEST_SUITE_END()
