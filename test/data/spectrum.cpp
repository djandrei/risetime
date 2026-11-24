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

#include <pv/data/spectrum.hpp>

using std::vector;

using namespace pv::data::spectrum;

namespace {

const double Pi = 3.14159265358979323846;

vector<float> tone(size_t length, double samplerate, double frequency,
	double amplitude, double offset = 0)
{
	vector<float> samples(length);
	for (size_t i = 0; i < length; i++)
		samples[i] = offset + amplitude * std::sin(2 * Pi * frequency * i / samplerate);
	return samples;
}

size_t peak_bin(const Spectrum &spectrum, size_t first_bin = 1)
{
	size_t peak = first_bin;
	for (size_t k = first_bin; k < spectrum.rms.size(); k++)
		if (spectrum.rms[k] > spectrum.rms[peak])
			peak = k;
	return peak;
}

}

BOOST_AUTO_TEST_SUITE(SpectrumTest)

BOOST_AUTO_TEST_CASE(SingleTone)
{
	const size_t length = 4096;
	const double samplerate = 1000000;
	const size_t bin = 300;
	const double frequency = bin * samplerate / length;
	const double amplitude = 1.5;

	const vector<float> samples = tone(length, samplerate, frequency, amplitude);

	for (const Window window : {Window::Rectangle, Window::Hann, Window::Hamming,
		Window::Blackman, Window::FlatTop}) {
		const Spectrum spectrum = compute(samples.data(), length, samplerate,
			window, false);

		BOOST_REQUIRE_EQUAL(spectrum.rms.size(), length / 2 + 1);
		BOOST_CHECK_CLOSE(spectrum.bin_width, samplerate / length, 1e-9);
		BOOST_CHECK_EQUAL(peak_bin(spectrum), bin);
		BOOST_CHECK_CLOSE(spectrum.rms[bin], amplitude / std::sqrt(2.0), 0.2);
		BOOST_CHECK_SMALL(spectrum.rms[bin + 20], 1e-3);
		BOOST_CHECK_SMALL(spectrum.rms[0], 1e-3);
	}
}

BOOST_AUTO_TEST_CASE(OffBinTone)
{
	const size_t length = 4096;
	const double samplerate = 1000000;
	const double frequency = 300.5 * samplerate / length;
	const double rms = 1.0 / std::sqrt(2.0);

	const vector<float> samples = tone(length, samplerate, frequency, 1.0);

	const Spectrum rectangle = compute(samples.data(), length, samplerate,
		Window::Rectangle, false);
	const Spectrum flat_top = compute(samples.data(), length, samplerate,
		Window::FlatTop, false);

	BOOST_CHECK_LT(rectangle.rms[peak_bin(rectangle)], rms * 0.7);
	BOOST_CHECK_CLOSE(flat_top.rms[peak_bin(flat_top)], rms, 1.0);
}

BOOST_AUTO_TEST_CASE(DcComponent)
{
	const size_t length = 2048;
	const double samplerate = 48000;
	const vector<float> samples =
		tone(length, samplerate, 100 * samplerate / length, 0.5, 2.0);

	for (const Window window : {Window::Rectangle, Window::Hann}) {
		const Spectrum with_dc = compute(samples.data(), length, samplerate,
			window, false);
		const Spectrum without_dc = compute(samples.data(), length, samplerate,
			window, true);

		BOOST_CHECK_CLOSE(with_dc.rms[0], 2.0, 0.5);
		BOOST_CHECK_EQUAL(without_dc.rms[0], 0.0);
		BOOST_CHECK_CLOSE(without_dc.rms[100], 0.5 / std::sqrt(2.0), 0.5);
		BOOST_CHECK_EQUAL(peak_bin(without_dc, 0), 100u);
	}
}

BOOST_AUTO_TEST_CASE(Scaling)
{
	BOOST_CHECK_CLOSE(to_dbv(1.0) + 100, 100.0, 1e-9);
	BOOST_CHECK_CLOSE(to_dbv(10.0), 20.0, 1e-9);
	BOOST_CHECK_CLOSE(to_dbv(0.001), -60.0, 1e-9);
	BOOST_CHECK_CLOSE(to_dbv(0.0), -200.0, 1e-9);
	BOOST_CHECK_CLOSE(to_dbv(-1.0), -200.0, 1e-9);

	const size_t length = 1024;
	const vector<float> samples = tone(length, 1000, 100 * 1000.0 / length, 2.0);
	const Spectrum spectrum = compute(samples.data(), length, 1000,
		Window::Hann, true);
	BOOST_CHECK_CLOSE(to_dbv(spectrum.rms[100]), 20 * std::log10(std::sqrt(2.0)), 0.5);
}

BOOST_AUTO_TEST_CASE(OddLengthAndShortInput)
{
	const vector<float> samples = tone(1001, 1001, 50, 1.0);
	const Spectrum spectrum = compute(samples.data(), 1001, 1001,
		Window::Rectangle, false);

	BOOST_REQUIRE_EQUAL(spectrum.rms.size(), 501u);
	BOOST_CHECK_EQUAL(peak_bin(spectrum), 50u);
	BOOST_CHECK_CLOSE(spectrum.rms[50], 1.0 / std::sqrt(2.0), 0.1);

	BOOST_CHECK(compute(samples.data(), 1, 1000, Window::Hann, false).rms.empty());
	BOOST_CHECK(compute(nullptr, 100, 1000, Window::Hann, false).rms.empty());
}

BOOST_AUTO_TEST_CASE(Windows)
{
	for (const Window window : {Window::Hann, Window::Hamming, Window::Blackman,
		Window::FlatTop}) {
		const vector<double> w = window_coefficients(window, 101);
		BOOST_REQUIRE_EQUAL(w.size(), 101u);
		BOOST_CHECK_CLOSE(w[10], w[90], 1e-6);
		BOOST_CHECK_CLOSE(w[50], 1.0, 0.01);
		BOOST_CHECK_LT(w[0], 0.1);
	}

	const vector<double> rectangle = window_coefficients(Window::Rectangle, 10);
	for (const double c : rectangle)
		BOOST_CHECK_EQUAL(c, 1.0);
}

BOOST_AUTO_TEST_CASE(XYPairs)
{
	const vector<float> x = {1, 2, 3, 4, 5};
	const vector<float> y = {10, 20, 30};

	auto pairs = pair_xy(x.data(), x.size(), y.data(), y.size());
	BOOST_REQUIRE_EQUAL(pairs.size(), 3u);
	BOOST_CHECK_EQUAL(pairs[2].first, 3.0f);
	BOOST_CHECK_EQUAL(pairs[2].second, 30.0f);

	pairs = pair_xy(x.data(), x.size(), x.data(), x.size());
	BOOST_REQUIRE_EQUAL(pairs.size(), 5u);
	BOOST_CHECK_EQUAL(pairs[4].first, pairs[4].second);

	BOOST_CHECK(pair_xy(x.data(), 0, y.data(), y.size()).empty());
}

BOOST_AUTO_TEST_SUITE_END()
