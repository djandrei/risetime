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

#include "terminaltext.hpp"

#include <algorithm>
#include <cstdio>

using std::string;
using std::vector;

namespace pv {
namespace data {

static const uint8_t Escape = 0x1b;
static const size_t HexLineBytes = 16;
static const size_t EscapeSearchLimit = 256;

QStringList text_encoding_names()
{
	return {"ascii", "utf-8", "latin-1", "hex"};
}

bool parse_text_encoding(const QString &name, TextEncoding &encoding)
{
	static const TextEncoding encodings[] = {TextEncoding::Ascii,
		TextEncoding::Utf8, TextEncoding::Latin1, TextEncoding::Hex};

	const int index = text_encoding_names().indexOf(name.toLower());
	if (index < 0)
		return false;

	encoding = encodings[index];
	return true;
}

/// Length of the valid UTF-8 character at bytes[index], or 0.
static size_t utf8_length(const vector<uint8_t> &bytes, size_t index)
{
	const uint8_t lead = bytes[index];
	size_t length = 0;
	uint8_t low = 0x80, high = 0xbf; // allowed range of the second byte

	if ((lead >= 0xc2) && (lead <= 0xdf))
		length = 2;
	else if ((lead >= 0xe0) && (lead <= 0xef)) {
		length = 3;
		if (lead == 0xe0)
			low = 0xa0; // no overlong forms
		if (lead == 0xed)
			high = 0x9f; // no surrogates
	} else if ((lead >= 0xf0) && (lead <= 0xf4)) {
		length = 4;
		if (lead == 0xf0)
			low = 0x90;
		if (lead == 0xf4)
			high = 0x8f;
	} else
		return 0;

	if (index + length > bytes.size())
		return 0;
	if ((bytes[index + 1] < low) || (bytes[index + 1] > high))
		return 0;
	for (size_t i = 2; i < length; i++)
		if ((bytes[index + i] & 0xc0) != 0x80)
			return 0;

	return length;
}

size_t escape_sequence_length(const vector<uint8_t> &bytes, size_t index)
{
	const size_t size = bytes.size();
	if (index + 1 >= size)
		return 0;

	const uint8_t kind = bytes[index + 1];
	size_t i = index + 2;

	if (kind == '[') {
		// CSI: parameter bytes, intermediate bytes, one final byte.
		while ((i < size) && (bytes[i] >= 0x30) && (bytes[i] <= 0x3f))
			i++;
		while ((i < size) && (bytes[i] >= 0x20) && (bytes[i] <= 0x2f))
			i++;
		if (i >= size)
			return 0;
		return ((bytes[i] >= 0x40) && (bytes[i] <= 0x7e)) ? i - index + 1 : 2;
	}

	if ((kind == ']') || (kind == 'P') || (kind == '_') || (kind == '^')) {
		// OSC, DCS, APC, PM: up to BEL or ESC backslash.
		for (; i < size; i++) {
			if (bytes[i] == 0x07)
				return i - index + 1;
			if (bytes[i] == Escape) {
				if (i + 1 >= size)
					return 0;
				if (bytes[i + 1] == '\\')
					return i - index + 2;
			}
		}
		return 0;
	}

	// Other sequences: intermediate bytes and one final byte.
	i = index + 1;
	while ((i < size) && (bytes[i] >= 0x20) && (bytes[i] <= 0x2f))
		i++;
	if (i >= size)
		return 0;
	return ((bytes[i] >= 0x30) && (bytes[i] <= 0x7e)) ? i - index + 1 : 1;
}

static QString hex_dump(const vector<uint8_t> &bytes, uint64_t first_offset)
{
	QString text;
	char cell[16];

	for (size_t line = 0; line < bytes.size(); line += HexLineBytes) {
		snprintf(cell, sizeof(cell), "%08llx ",
			(unsigned long long)(first_offset + line));
		text += cell;

		QString printable;
		for (size_t i = 0; i < HexLineBytes; i++) {
			if (i == HexLineBytes / 2)
				text += ' ';
			if (line + i < bytes.size()) {
				const uint8_t byte = bytes[line + i];
				snprintf(cell, sizeof(cell), " %02x", byte);
				text += cell;
				printable += ((byte >= 0x20) && (byte < 0x7f)) ? QChar(byte) : QChar('.');
			} else
				text += "   ";
		}

		text += "  |" + printable + "|\n";
	}

	return text;
}

QString bytes_to_text(const vector<uint8_t> &bytes, TextEncoding encoding,
	EscapeMode escapes, uint64_t first_offset)
{
	if (encoding == TextEncoding::Hex)
		return hex_dump(bytes, first_offset);

	QString text;
	bool after_carriage_return = false;
	char escaped[8];
	size_t i = 0;

	while (i < bytes.size()) {
		const uint8_t byte = bytes[i];

		if ((byte == Escape) && (escapes == EscapeMode::Strip)) {
			const size_t length = escape_sequence_length(bytes, i);
			i += length ? length : bytes.size() - i;
			after_carriage_return = false;
			continue;
		}

		if (byte == '\n') {
			if (!after_carriage_return)
				text += '\n';
			after_carriage_return = false;
			i++;
			continue;
		}

		after_carriage_return = (byte == '\r');

		if (byte == '\r') {
			text += '\n';
			i++;
			continue;
		}

		if ((byte == '\t') || ((byte >= 0x20) && (byte < 0x7f))) {
			text += QChar(byte);
			i++;
			continue;
		}

		if ((encoding == TextEncoding::Utf8) && (byte >= 0x80)) {
			const size_t length = utf8_length(bytes, i);
			if (length) {
				text += QString::fromUtf8(
					reinterpret_cast<const char*>(bytes.data() + i), length);
				i += length;
				continue;
			}
		}

		if ((encoding == TextEncoding::Latin1) && (byte >= 0xa0)) {
			text += QChar(byte);
			i++;
			continue;
		}

		snprintf(escaped, sizeof(escaped), "\\x%02X", byte);
		text += escaped;
		i++;
	}

	return text;
}

size_t safe_text_cut(const vector<uint8_t> &bytes, size_t start, size_t end,
	TextEncoding encoding)
{
	const size_t size = bytes.size();
	if (end >= size)
		return size;
	if (end <= start)
		end = start + 1;

	size_t cut = end;

	if (encoding == TextEncoding::Hex) {
		const size_t lines = std::max<size_t>(1, (cut - start) / HexLineBytes);
		return std::min(size, start + lines * HexLineBytes);
	}

	// Not inside an escape sequence: only the last ESC before the cut can
	// start a sequence that reaches past it. The cut moves before the
	// sequence, or after it when the sequence starts the piece.
	const size_t lowest = (cut - start > EscapeSearchLimit) ?
		cut - EscapeSearchLimit : start;
	for (size_t k = cut; k > lowest; k--)
		if (bytes[k - 1] == Escape) {
			const size_t sequence = k - 1;
			const size_t length = escape_sequence_length(bytes, sequence);
			if ((length == 0) || (sequence + length > cut))
				cut = (sequence > start) ? sequence :
					(length ? sequence + length : size);
			break;
		}

	// Not inside a UTF-8 character.
	if (encoding == TextEncoding::Utf8) {
		size_t lead = cut;
		while ((lead > start) && (cut - lead < 3) &&
			((bytes[lead - 1] & 0xc0) == 0x80))
			lead--;
		if (lead > start) {
			const uint8_t byte = bytes[lead - 1];
			const size_t length = (byte >= 0xf0) ? 4 : (byte >= 0xe0) ? 3 :
				(byte >= 0xc0) ? 2 : 1;
			if (lead - 1 + length > cut)
				cut = (lead - 1 > start) ? lead - 1 :
					std::min(size, lead - 1 + length);
		}
	}

	// Not between CR and LF.
	if ((cut < size) && (bytes[cut - 1] == '\r') && (bytes[cut] == '\n'))
		cut++;

	return cut;
}

string render_terminal_text(vector<TerminalEvent> events)
{
	std::stable_sort(events.begin(), events.end(),
		[](const TerminalEvent &a, const TerminalEvent &b) {
			return a.sample < b.sample;
		});

	vector<uint8_t> bytes;
	for (const TerminalEvent &event : events)
		bytes.insert(bytes.end(), event.bytes.begin(), event.bytes.end());

	return bytes_to_text(bytes, TextEncoding::Ascii, EscapeMode::Keep)
		.toStdString();
}

} // namespace data
} // namespace pv
