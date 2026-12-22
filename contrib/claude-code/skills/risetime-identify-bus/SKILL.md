---
name: risetime-identify-bus
description: Find out which buses run on the channels of a Risetime capture - UART, I2C, SPI, 1-Wire or CAN - with their pins and settings, and decode them. Use when asked what is on the wires, which protocol a line carries or how a bus is configured.
---

# Identify a bus

1. Get a capture: the `capture_id` the user named, or `list_captures` for the latest one. With
   only a device, `start_capture` with `mode` `timed` for long enough to see traffic (1000 ms
   if the user gave no time), then `wait_capture` until `state` is `ended`.
2. `summarize_capture` for an overview: which channels toggle, which are periodic, which look
   like a UART.
3. `detect_protocols` on the capture (narrow it with `channels`, `start_ms` and `end_ms` if the
   capture is long). Each candidate has a protocol, the channel of each role, decoder options,
   a `confidence` and the `evidence` for it. Its `verified` says what decoding found in the
   checked window (`start_ms` to `end_ms`): the decoded `units` and the `warnings`. Prefer
   candidates with many units and no warnings; one with no units was not borne out. The
   summary's protocols line says which channels and window the last detection covered.
4. For the best candidates, `add_decoder` with their `add_decoder` arguments, then
   `get_decoder_rows` (or `get_decoder_text` for a UART) to show what the bus carries: device
   addresses, commands, data. Pass `rows` to `get_decoder_rows`, the `description` of the
   rows you want from the decoder's `annotation_rows` in `list_decoders` (with `filter` set
   to the decoder), so that only the rows that carry the content come back, for example
   I²C's "Address/Data" rather than every bit; unknown names are refused.
5. When nothing is found, `analyze_channels` shows each channel's activity; `list_decoders`
   lists every decoder with its channels and options, for protocols detection does not cover.
   Say which channels were idle: a bus may not have been active during the capture.
6. Report each bus with its pins, settings and confidence, and what it carried.
