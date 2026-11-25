def measure(data, samplerate):
    rising = []
    high = 0
    previous = None
    for index, level in enumerate(data):
        if level:
            high += 1
        if previous is not None and level and not previous:
            rising.append(index)
        previous = level

    result = {'Rising edges': len(rising)}
    if len(data) > 0:
        result['Duty cycle (%)'] = 100.0 * high / len(data)

    if len(rising) >= 2:
        periods = [b - a for a, b in zip(rising, rising[1:])]
        mean = sum(periods) / len(periods)
        result['Mean frequency (Hz)'] = samplerate / mean
        result['Minimum frequency (Hz)'] = samplerate / max(periods)
        result['Maximum frequency (Hz)'] = samplerate / min(periods)
        result['Period jitter (s)'] = (max(periods) - min(periods)) / samplerate

    return result
