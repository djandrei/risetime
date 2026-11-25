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

#include "valueformat.hpp"

#include <QRegularExpression>

namespace pv {
namespace data {
namespace decode {

QString format_value_text(const QString &text, ValueFormat format)
{
	if (format == ValueFormat::Original)
		return text;

	static const QRegularExpression pattern(
		"^(.*[ :=])?(0x)?([0-9A-F]{2}(?:[0-9A-F]{2}){0,7})$");
	const QRegularExpressionMatch match = pattern.match(text);
	if (!match.hasMatch())
		return text;

	const QString prefix = match.captured(1);
	const QString digits = match.captured(3);

	bool ok = false;
	const qulonglong value = digits.toULongLong(&ok, 16);
	if (!ok)
		return text;

	switch (format) {
	case ValueFormat::Hexadecimal:
		return prefix + "0x" + digits;
	case ValueFormat::Decimal:
		return prefix + QString::number(value);
	case ValueFormat::Octal:
		return prefix + "0o" + QString::number(value, 8);
	case ValueFormat::Binary:
		return prefix + "0b" +
			QString::number(value, 2).rightJustified(digits.size() * 4, '0');
	case ValueFormat::Ascii: {
		QString characters;
		for (int i = 0; i < digits.size(); i += 2) {
			const int byte = digits.mid(i, 2).toInt(nullptr, 16);
			characters += ((byte >= 0x20) && (byte < 0x7f)) ? QChar(byte) : QChar('.');
		}
		return prefix + "'" + characters + "'";
	}
	default:
		return text;
	}
}

} // namespace decode
} // namespace data
} // namespace pv
