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

#ifndef RISETIME_PV_BACKEND_STRUTIL_HPP
#define RISETIME_PV_BACKEND_STRUTIL_HPP

#include <cstdint>

#include <QString>

namespace pv {
namespace backend {

QString period_string(uint64_t p, uint64_t q);
QString voltage_string(uint64_t p, uint64_t q);
QString si_string_u64(uint64_t value, const char *unit);
bool parse_sizestring(const QString &text, uint64_t &value);

} // namespace backend
} // namespace pv

#endif // RISETIME_PV_BACKEND_STRUTIL_HPP
