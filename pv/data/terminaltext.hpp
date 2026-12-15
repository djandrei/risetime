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

#ifndef RISETIME_PV_DATA_TERMINALTEXT_HPP
#define RISETIME_PV_DATA_TERMINALTEXT_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <QString>
#include <QStringList>

namespace pv {
namespace data {

struct TerminalEvent
{
	uint64_t sample;
	std::vector<uint8_t> bytes;
};

enum class TextEncoding { Ascii, Utf8, Latin1, Hex };

/**
 * What happens to terminal escape sequences (ESC [ ... m and the like):
 * removed, kept as text (ESC written as \x1B), or, for Colour, removed after
 * their colours and bold are applied to the text style.
 */
enum class EscapeMode { Strip, Keep, Colour };

/// Colours are 0-15 (the 8 basic colours, then their bright forms); -1 is
/// the default.
struct TextStyle
{
	int foreground = -1;
	int background = -1;
	bool bold = false;

	bool operator==(const TextStyle &other) const;
	bool operator!=(const TextStyle &other) const;
};

/// What a conversion carries over to the bytes that follow.
struct TextState
{
	/// A CR whose meaning depends on the next byte: with an LF it is one
	/// line break, otherwise a return to the start of the line.
	bool pending_cr = false;
	TextStyle style;
};

/// Receives each piece of text (a character, \xNN, a line break "\n",
/// "\r", a return to the start of the line, or "\b", a step back by one
/// character; after these the following text overwrites the line as on a
/// terminal) with its style and the index of the byte it comes from.
typedef std::function<void (const QString &text, const TextStyle &style,
	size_t byte_index)> TextOutput;

/**
 * Converts bytes[start, end) in any encoding but Hex, continuing from
 * state. With hold_incomplete, an escape sequence or UTF-8 character that
 * is cut off at end is left for later. Returns where it stopped.
 */
size_t convert_bytes(const std::vector<uint8_t> &bytes, size_t start,
	size_t end, TextEncoding encoding, EscapeMode escapes, TextState &state,
	const TextOutput &output, bool hold_incomplete);

/// Names used by the automation interface: ascii, utf-8, latin-1, hex.
QStringList text_encoding_names();
bool parse_text_encoding(const QString &name, TextEncoding &encoding);

/**
 * Converts decoder output bytes to text. LF and CR LF end a line; any other
 * CR returns to the start of the line, and the text after it overwrites
 * the line as on a terminal (one character per byte, \xNN counted as four);
 * a backspace steps back one character within the line, and NUL shows
 * nothing; tabs are kept; bytes the encoding cannot show, control bytes included,
 * become \xNN. Hex gives a dump of 16 bytes per line, with offsets counted
 * from first_offset. This is the one converter used by the terminal view
 * and the automation interface, so both show the same text.
 */
QString bytes_to_text(const std::vector<uint8_t> &bytes, TextEncoding encoding,
	EscapeMode escapes, uint64_t first_offset = 0);

/**
 * Length of the escape sequence starting at bytes[index] (an ESC), or 0
 * if it is not complete within bytes.
 */
size_t escape_sequence_length(const std::vector<uint8_t> &bytes, size_t index);

/**
 * The position at or near end where the bytes from start can be cut so that
 * converting the pieces separately gives the same text as converting them
 * together: never inside a line that a CR or backspace overwrites, a UTF-8
 * character, an escape sequence, or (for Hex) a 16-byte line. The result
 * lies after start. It is past end when a character, sequence or line that starts the
 * piece is longer than it.
 */
size_t safe_text_cut(const std::vector<uint8_t> &bytes, size_t start,
	size_t end, TextEncoding encoding);

/// The bytes of all events in sample order, as ASCII with escape sequences
/// kept (written as \x1B).
std::string render_terminal_text(std::vector<TerminalEvent> events);

} // namespace data
} // namespace pv

#endif // RISETIME_PV_DATA_TERMINALTEXT_HPP
