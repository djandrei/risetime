# Risetime plugin for Claude Code

This plugin connects Claude Code to Risetime, the logic
analyzer program, through Risetime's MCP server, and adds skills:

- `risetime`: tokens, scopes, folders and the rules for working on a bench;
- `risetime-boot-log`: capture a board's serial boot log and read it;
- `risetime-identify-bus`: find UART, I2C, SPI, 1-Wire or CAN on the channels;
- `risetime-measure`: frequency, duty cycle, pulse widths, delays and levels.

The three workflow skills are also Risetime's MCP prompts (`capture_boot_log`,
`identify_bus`, `measure_signal`), compiled into the program from these files.

## Install

1. Make a token in Risetime (Settings, Automation, New token), or run
   `risetime --create-token claude-code`.
2. Add this folder as a marketplace and install the plugin. With the Debian
   package:

       claude plugin marketplace add /usr/share/risetime/claude-code
       claude plugin install risetime@risetime

   From the source tree, use the path of `contrib/claude-code`.
3. Claude Code asks for the token (kept in its credential store) and the
   port (47810 unless Risetime's settings say otherwise).

Risetime must be running (the window, or `risetime --headless`) for the tools
to answer.

## Privacy

The MCP server is Risetime on your own computer, at 127.0.0.1. The plugin
sends nothing anywhere else; what Claude Code does with the results is up to
your Claude Code settings. The token gives the access you chose for it when
you made it (scopes, folder, expiry) and can be turned off in Risetime at any
time.
