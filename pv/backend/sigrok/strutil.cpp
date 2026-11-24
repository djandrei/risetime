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

#include <pv/backend/strutil.hpp>

#include <glib.h>
#include <libsigrok/libsigrok.h>

namespace pv {
namespace backend {

static QString take_string(char *s)
{
	const QString result = QString::fromUtf8(s);
	g_free(s);
	return result;
}

QString period_string(uint64_t p, uint64_t q)
{
	return take_string(sr_period_string(p, q));
}

QString voltage_string(uint64_t p, uint64_t q)
{
	return take_string(sr_voltage_string(p, q));
}

QString si_string_u64(uint64_t value, const char *unit)
{
	return take_string(sr_si_string_u64(value, unit));
}

bool parse_sizestring(const QString &text, uint64_t &value)
{
	return sr_parse_sizestring(text.toUtf8().data(), &value) == SR_OK;
}

} // namespace backend
} // namespace pv
