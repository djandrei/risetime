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

bool TextStyle::operator==(const TextStyle &other) const
{
	return (foreground == other.foreground) &&
		(background == other.background) && (bold == other.bold);
}

bool TextStyle::operator!=(const TextStyle &other) const
{
	return !(*this == other);
}

/// Applies the parameters of an SGR sequence (ESC [ ... m) to a style.
static void apply_sgr(const vector<uint8_t> &bytes, size_t first, size_t last,
	TextStyle &style)
{
	vector<int> values(1, 0);
	for (size_t i = first; i < last; i++) {
		if ((bytes[i] >= '0') && (bytes[i] <= '9'))
			values.back() = values.back() * 10 + (bytes[i] - '0');
		else if (bytes[i] == ';')
			values.push_back(0);
		else
			return; // private or unusual parameters: ignored
	}

	for (size_t i = 0; i < values.size(); i++) {
		const int value = values[i];
		if (value == 0)
			style = TextStyle();
		else if (value == 1)
			style.bold = true;
		else if (value == 22)
			style.bold = false;
		else if ((value >= 30) && (value <= 37))
			style.foreground = value - 30;
		else if ((value >= 90) && (value <= 97))
			style.foreground = value - 90 + 8;
		else if (value == 39)
			style.foreground = -1;
		else if ((value >= 40) && (value <= 47))
			style.background = value - 40;
		else if ((value >= 100) && (value <= 107))
			style.background = value - 100 + 8;
		else if (value == 49)
			style.background = -1;
		else if ((value == 38) || (value == 48)) {
			// 256-colour and RGB forms are skipped with their arguments.
			if ((i + 1 < values.size()) && (values[i + 1] == 5))
				i += 2;
			else if ((i + 1 < values.size()) && (values[i + 1] == 2))
				i += 4;
		}
	}
}

size_t convert_bytes(const vector<uint8_t> &bytes, size_t start, size_t end,
	TextEncoding encoding, EscapeMode escapes, TextState &state,
	const TextOutput &output, bool hold_incomplete)
{
	char escaped[8];
	size_t i = start;
	end = std::min(end, bytes.size());

	while (i < end) {
		const uint8_t byte = bytes[i];

		// LF and CR LF end a line. A CR followed by anything else returns
		// to the start of the line (so LF CR, used by old U-Boot, is one
		// line break), which is only known once the next byte is there.
		if (state.pending_cr) {
			state.pending_cr = false;
			if (byte == '\n') {
				output("\n", state.style, i);
				i++;
				continue;
			}
			output("\r", state.style, i);
		}

		if (byte == '\r') {
			state.pending_cr = true;
			i++;
			continue;
		}

		if (byte == '\n') {
			output("\n", state.style, i);
			i++;
			continue;
		}

		// As on a terminal: NUL shows nothing, and backspace moves back one
		// character, which the text after it overwrites.
		if (byte == 0x00) {
			i++;
			continue;
		}
		if (byte == 0x08) {
			output("\b", state.style, i);
			i++;
			continue;
		}

		if ((byte == Escape) && (escapes != EscapeMode::Keep)) {
			const size_t length = escape_sequence_length(bytes, i);
			if ((length == 0) || (i + length > end)) {
				if (hold_incomplete)
					return i;
				return end; // cut off for good: dropped
			}
			if ((escapes == EscapeMode::Colour) && (bytes[i + 1] == '[') &&
				(bytes[i + length - 1] == 'm'))
				apply_sgr(bytes, i + 2, i + length - 1, state.style);
			i += length;
			continue;
		}

		if ((byte == '\t') || ((byte >= 0x20) && (byte < 0x7f))) {
			output(QString(QChar(byte)), state.style, i);
			i++;
			continue;
		}

		if ((encoding == TextEncoding::Utf8) && (byte >= 0x80)) {
			const size_t length = utf8_length(bytes, i);
			if (length && (i + length <= end)) {
				output(QString::fromUtf8(
					reinterpret_cast<const char*>(bytes.data() + i), length),
					state.style, i);
				i += length;
				continue;
			}
			// A character that may still be completed by later bytes.
			const size_t expected = (byte >= 0xf0) ? 4 : (byte >= 0xe0) ? 3 :
				(byte >= 0xc0) ? 2 : 1;
			if (hold_incomplete && (expected > 1) && (i + expected > end)) {
				bool continuations = true;
				for (size_t k = i + 1; k < end; k++)
					continuations = continuations && ((bytes[k] & 0xc0) == 0x80);
				if (continuations)
					return i;
			}
		}

		if ((encoding == TextEncoding::Latin1) && (byte >= 0xa0)) {
			output(QString(QChar(byte)), state.style, i);
			i++;
			continue;
		}

		snprintf(escaped, sizeof(escaped), "\\x%02X", byte);
		output(QString::fromLatin1(escaped), state.style, i);
		i++;
	}

	// Nothing follows: a last CR is a return to the start of the line.
	if (state.pending_cr && !hold_incomplete && (i > start)) {
		state.pending_cr = false;
		output("\r", state.style, i - 1);
	}

	return i;
}

QString bytes_to_text(const vector<uint8_t> &bytes, TextEncoding encoding,
	EscapeMode escapes, uint64_t first_offset)
{
	if (encoding == TextEncoding::Hex)
		return hex_dump(bytes, first_offset);

	QString text;
	TextState state;
	int line_begin = 0; // where the last line starts in text
	int column = -1;    // where a CR left the cursor; -1: at the end
	convert_bytes(bytes, 0, bytes.size(), encoding,
		(escapes == EscapeMode::Keep) ? EscapeMode::Keep : EscapeMode::Strip,
		state, [&](const QString &piece, const TextStyle&, size_t) {
			if (piece == "\n") {
				text += piece;
				line_begin = text.size();
				column = -1;
			} else if (piece == "\r")
				column = (line_begin < text.size()) ? line_begin : -1;
			else if (piece == "\b") {
				if (column < 0)
					column = text.size();
				if (column > line_begin)
					column--;
			} else if (column < 0)
				text += piece;
			else {
				text.replace(column, std::min<int>(piece.size(),
					text.size() - column), piece);
				column += piece.size();
				if (column >= text.size())
					column = -1;
			}
		}, false);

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

	// Not inside a line that a CR or backspace overwrites: the text on both
	// sides of the cut must be in the same piece. Such a line holds a
	// backspace or a CR that is not followed by LF; the cut moves to the
	// start of the line, or past its end when the line starts the piece.
	if ((cut < size) && (bytes[cut - 1] != '\n')) {
		size_t line_begin = cut;
		while ((line_begin > start) && (bytes[line_begin - 1] != '\n'))
			line_begin--;
		size_t line_end = cut;
		while ((line_end < size) && (bytes[line_end] != '\n'))
			line_end++;
		if (line_end < size)
			line_end++; // the LF

		bool overwritten = false;
		for (size_t k = line_begin; (k < line_end) && !overwritten; k++)
			overwritten = (bytes[k] == 0x08) || ((bytes[k] == '\r') &&
				(k + 1 < line_end) && (bytes[k + 1] != '\n'));

		if (overwritten)
			cut = (line_begin > start) ? line_begin : line_end;
	}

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
