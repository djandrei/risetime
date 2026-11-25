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

#ifndef RISETIME_PV_EXTENSIONS_MEASUREMENTHOST_HPP
#define RISETIME_PV_EXTENSIONS_MEASUREMENTHOST_HPP

#include <cstdint>
#include <utility>
#include <vector>

#include <QString>

#include "extension.hpp"

namespace pv {
namespace extensions {

struct MeasurementRule
{
	QString type;
	double value;
	QString label;
};

struct MeasurementResult
{
	bool ok = false;
	QString error;
	std::vector<std::pair<QString, double>> metrics;
	std::vector<MeasurementRule> rules;
};

MeasurementResult run_measurement(const Extension &extension,
	const std::vector<float> &analog, const std::vector<uint8_t> &digital,
	double samplerate);

} // namespace extensions
} // namespace pv

#endif // RISETIME_PV_EXTENSIONS_MEASUREMENTHOST_HPP
