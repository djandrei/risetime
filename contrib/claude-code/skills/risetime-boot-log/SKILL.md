---
name: risetime-boot-log
description: Capture the serial boot log of a board with Risetime - find the console line and baud rate, decode it as UART and read the text. Use when asked for a boot log, console output or UART text from hardware on a Risetime analyzer.
---

# Capture a boot log

1. `list_devices`: take the analyzer's `device_id` (the device the user named, if any). Do
   not use the demo device for real hardware.
2. `start_capture` with `mode` `timed`, the channels wired to the board, a `duration_ms` long
   enough for the boot (10000 ms if the user gave no time) and a `save_path` in the token
   folder, so the capture survives. To start exactly at power-on, use `mode` `triggered` with a
   pulse trigger on the console line instead: `"polarity": "low", "min_us": 1000` catches the
   line rising from an unpowered board at 115200 Bd.
3. Ask the user to power the board on, unless it is already booting. You do not switch power
   yourself.
4. `wait_capture` in steps until `state` is `ended`.
5. `detect_protocols` (or `analyze_channels`) on the capture: it names the console channel,
   its baud rate and the ready `add_decoder` arguments of the UART candidate. Check the
   candidate's `verified`: decoded `units` (characters) and no `warnings` in its window mean
   the baud rate fits. With few units or many warnings, narrow `start_ms` and `end_ms` to
   where the console is busy and detect again.
6. `add_decoder` with those arguments (`decoder` `uart`, `channels` `{"rx": ...}`,
   `options` `{"baudrate": ...}`).
7. `get_decoder_text` page by page (`offset`, `limit`); use `find` to jump to a word such as
   `error` or `panic`. Report the log, or the part the user asked about, with the times of
   notable lines.
   Note: sigrok's uart decoder counts stop bits as "RX parity OK bits"; at 8N1 that does
   not mean the line has parity.
8. If the text is garbled, check the baud rate (`measure` on the channel gives the shortest
   pulse) and the polarity (`invert_rx`), remove the decoder and add it again.
9. Leave the capture open if the user may look at it in the window; otherwise `close_capture`.
