---
name: risetime
description: Use the Risetime logic analyzer through its MCP tools - tokens, folders, scopes, captures and the rules for working on someone's bench. Read before the first Risetime tool call.
---

# Working with Risetime

Risetime is a logic analyzer program. Its MCP server runs on the owner's computer at
127.0.0.1 and exposes the analyzer as tools. You see only the tools the token allows:

- `read`: devices, captures, decoded data and the analysis tools (`analyze_channels`,
  `detect_protocols`, `measure`, `find_pattern`, `summarize_capture`);
- `capture`: starting, stopping and closing captures, adding decoders;
- `files`: saving, loading and exporting, only inside the token's folder (`list_files`
  shows it; `app_info` names it).

Rules:

- Start with `app_info` and `list_devices`. A device id comes from `list_devices`; never guess
  one.
- Prefer the analysis tools to raw samples: `summarize_capture` first, then `analyze_channels`,
  `detect_protocols` and `measure`. They answer in numbers and short text; raw exports are for
  files.
- Long captures: call `wait_capture` in steps (it returns before the call times out) until
  `state` is `ended`.
- Read decoded text page by page with `get_decoder_text` (`offset`, `limit`, `find`). For
  annotations, `get_decoder_rows` filters by `rows` and `classes`, named by their
  descriptions as `list_decoders` gives them (`annotation_rows`, `annotations`).
- Close captures you started with `close_capture` when you are done; save first with
  `save_capture` or `save_path` if the owner may want the data.
- Risetime only listens. Do not power, reset or send data to the device under test, and do
  not transmit on any serial adapter, unless the owner asks you to.
- Errors name what was wrong and what to do; read them before retrying.
- The resource `risetime://manual/automation` holds the full manual chapter on these tools.
