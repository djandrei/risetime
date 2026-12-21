<picture>
  <source media="(prefers-color-scheme: dark)" srcset="icons/risetime-wordmark-dark.svg">
  <img src="icons/risetime-wordmark.svg" alt="Risetime" width="380">
</picture>

# Risetime

Risetime is an agentic-first logic analyzer and oscilloscope program: it is built to be driven by
AI agents and scripts as much as by a person. While it runs, a server on 127.0.0.1 (MCP and
JSON-RPC, with access tokens) lets an agent capture, find which protocols run on which wires,
measure, and read decoded data such as a boot log, while the person at the bench sees the same
captures in the window. It records, analyzes, decodes and exports logic and analog data, and works
as an ordinary graphical program without any agent.

It is derived from [PulseView](https://sigrok.org/wiki/PulseView), the graphical frontend of the
sigrok suite, and uses libsigrok and libsigrokdecode for its devices and protocol decoders. It
adds the features of DreamSourceLab's DSView, including an optional second device library for
DreamSourceLab instruments (DSLogic, DSCope), and an automation server that scripts and AI tools
can drive.

The name refers to the rise-time measurement: how long an edge takes to go from 10% to 90% of its
swing.

![Risetime with a router's boot capture: the UART line and its decoder in the trace view, and the decoded U-Boot and Linux boot log in the Terminal View, opened by an AI agent through the automation server](manual/images/rt_boot_log.png)

An agent captured this router's power-on through the automation server, found the console's
channel and baud rate, and added a UART decoder; the Terminal View opened by itself with the
boot log.


## Features

- Agents and scripts: an MCP server (tools, resources, prompts, progress) and a JSON-RPC server
  on the loopback address, on by default, with tokens that limit what each client may do and
  where it may write. Tools for protocol detection (UART, I²C, SPI, 1-Wire, CAN), measurements,
  capture summaries sized for a model, decoded text and events; a Python client
  (`python3-risetime`) and a Claude Code plugin with skills.
- Devices: logic analyzers, oscilloscopes and mixed-signal devices supported by libsigrok, and,
  when built with `-DENABLE_DSL=ON`, DreamSourceLab devices with their logic analyzer,
  oscilloscope and data acquisition modes.
- Capture modes and triggers: single, repetitive and loop capture, glitch filter, simple, pulse
  and protocol triggers.
- Protocol decoding with the libsigrokdecode decoders and decoder stacking, plus decoders ported
  from DSView (`decoders/`).
- Measurement, search and analysis: measure panel, search panel, cursors and markers, spectrum,
  X-Y and terminal views, decoder table.
- Extensions: measurements and decoders written in Python (`extensions/`).
- Import and export in the sigrok formats.

![Risetime decoding an I²C capture with the 24xx EEPROM decoder stacked on the I²C decoder](manual/images/pv_decoders_3.png)

The user manual in `manual/` describes each feature.


## Building

Requirements:

- libsigrok and its C++ bindings (0.5.2 or later), libsigrokdecode (0.5.2 or later)
- Qt 6.4 or later with the Svg, LinguistTools and HttpServer modules (6.8 or later for
  progress and events); Qt 5.3 or later only with `-DENABLE_AUTOMATION=OFF`
- glibmm, Boost, FFTW3, libzip, Python 3 with its development files
- CMake and a C++17 compiler

```
cmake -B build
cmake --build build
cmake --install build
```

| Option | Effect |
|---|---|
| `-DENABLE_DSL=ON` | Build the backend for DreamSourceLab devices. Linux only. |
| `-DENABLE_AUTOMATION=OFF` | Build without the automation server, which is built by default and needs Qt 6.4 or later with the Qt HttpServer module. Needed when only Qt 5 is installed. |
| `-DENABLE_DECODE=OFF` | Build without protocol decoders and extensions. |
| `-DENABLE_TESTS=ON` | Build the test program, `build/test/risetime-test`. |

On Linux, a program not run as root can only open USB devices that udev rules allow; libsigrok
ships rules for the devices it supports. DreamSourceLab devices need firmware files that are not
part of Risetime. The installation chapter of the manual covers both.


## Automation

Risetime runs a server on `127.0.0.1:47810` whenever it runs (`--no-automation` or the settings
switch it off; `risetime --headless` runs the server without a window):

- `/rpc`: JSON-RPC 2.0 over HTTP, for scripts;
- `/mcp`: an MCP server over Streamable HTTP, for AI tools.

Every request needs a token, created on the Automation page of the settings (the window offers
it while there is none) or with `risetime --create-token NAME`, and sent as
`Authorization: Bearer rt_...`. A token allows reading, capturing and file access separately,
and file paths only in its own folder.

To connect an AI tool:

- Claude Code: `claude mcp add --transport http risetime http://127.0.0.1:47810/mcp --header
  "Authorization: Bearer rt_..."` (the token dialog copies it), or the plugin in
  `contrib/claude-code` (installed in `/usr/share/risetime/claude-code`), which adds skills:
  `claude plugin marketplace add /usr/share/risetime/claude-code`, then
  `claude plugin install risetime@risetime`.
- Other MCP clients: the token dialog copies an `mcpServers` JSON entry.
- Python: `python3-risetime` (`python/`), `client = risetime.Client()`.

Agents can capture, detect the buses on the wires, measure, summarize a capture and read decoded
data such as a boot log directly; the Terminal View shows that log in the window as it arrives.
`GET /events` streams what happens to captures. The automation chapter of the manual lists the
commands.


## Status

Risetime is built and packaged on Linux only: a Debian package (`debian/`, packages `risetime`
and `python3-risetime`) and a tarball or `.deb` through `cpack`. Windows and macOS builds have not
been made.


## Copyright and license

Risetime is licensed under the terms of the GNU General Public License (GPL), version 3 or later.

While some individual source code files are licensed under the GPLv2+, and
some files are licensed under the GPLv3+ or MIT, this doesn't change the fact
that the program as a whole is licensed under the terms of the GPLv3+ (e.g.
also due to the fact that it links against GPLv3+ libraries).

Please see the individual source files for the full list of copyright holders.

The DreamSourceLab device library in `third_party/dsl/` comes from DSView; its origin, commit and
licences are listed in `third_party/dsl/README`.


## Copyright notices

A copyright notice indicating a range of years, must be interpreted as having
had copyrightable material added in each of those years.

Example:

```
 Copyright (C) 2010-2013 Contributor Name
```

is to be interpreted as

```
 Copyright (C) 2010,2011,2012,2013 Contributor Name
```


## Resource authors and licenses

```
icons/application-exit.png,
icons/document-new.png,
icons/document-open.png,
icons/document-save-as.png,
icons/edit-paste.svg,
icons/help-browser.png,
icons/media-playback-pause.png,
icons/media-playback-start.png,
icons/preferences-system.png,
icons/search.svg,
icons/window-new.png,
icons/zoom-fit-best.png,
icons/zoom-in.png,
icons/zoom-out.png: Tango Icon Library
  http://tango.freedesktop.org/Tango_Desktop_Project
  License:
    Public Domain

icons/information.svg: Bobarino
  https://en.wikipedia.org/wiki/File:Information.svg
  License:
    GFDL 1.2 or later / CC-BY-SA 3.0
    https://en.wikipedia.org/wiki/File:Information.svg#Licensing

icons/add-math-channel.svg: Inductiveload
  https://en.wikipedia.org/wiki/File:Icon_Mathematical_Plot.svg
  License:
    Public Domain

QDarkStyleSheet: Colin Duquesnoy
  https://github.com/ColinDuquesnoy/QDarkStyleSheet
  License:
    CC-BY 4.0
    https://github.com/ColinDuquesnoy/QDarkStyleSheet/blob/master/LICENSE.md

DarkStyle: Juergen Skrotzky
  https://github.com/Jorgen-VikingGod/Qt-Frameless-Window-DarkStyle
  License:
    MIT license
    https://github.com/Jorgen-VikingGod/Qt-Frameless-Window-DarkStyle#licence

QHexView: Victor Anjin
  https://github.com/virinext/QHexView
  License:
    MIT license
    https://github.com/virinext/QHexView/blob/master/LICENSE

ExprTk: Arash Partow
  https://www.partow.net/programming/exprtk/index.html
  License:
    MIT license
```
