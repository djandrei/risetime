---
name: risetime-measure
description: Measure a signal in a Risetime capture - frequency, period, duty cycle, pulse widths, glitches, delays between channels and analog levels. Use when asked how fast, how long, how stable or how far apart signals are.
---

# Measure a signal

1. Take the `capture_id` and `channel` the user named; `list_captures` and
   `summarize_capture` show what is there if they did not.
2. `measure` with `channels` set to the channel (and others to compare). Read:
   - `periodic` first: only a signal that repeats with one period (a clock, PWM) has
     `frequency_hz`, `period_us` and `duty_cycle_percent`; they are null for data lines such
     as a UART, whose `high_fraction` (share of time high) and pulse widths still apply;
   - `high_us` and `low_us` (`min`, `max`, `mean`, `stddev`) for pulse widths and jitter;
   - `glitches`, with `min_pulse_ns` set to the shortest pulse that is valid;
   - with `reference_channel`, `delay_from_reference_us`: skew, setup and hold times; set
     `reference_edge` to `rising` or `falling` to measure from one edge of the reference only,
     such as the clock edge that samples the data or the falling edge of a chip select;
   - for analog channels `min`, `max`, `peak_to_peak`, `mean` and `rms`, and `periodic`:
     only a periodic analog signal has `frequency_hz` and `period_us`, null otherwise.
3. Limit the range with `start_ms` and `end_ms` to measure one burst or one phase.
4. `find_pattern` finds the moments to look at, for example where a chip select falls while a
   clock is high; measure around them.
5. `truncated` means the range held more edges than were measured: narrow the range.
6. Report values with units and the range they come from; give the sample rate when a value
   is close to one sample period (`1 / samplerate`), since it then limits the precision.
