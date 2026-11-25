import math


def measure(data, samplerate):
    count = len(data)
    if count == 0:
        return {}

    mean = sum(data) / count
    square_sum = sum(value * value for value in data)
    rms = math.sqrt(square_sum / count)
    ac_rms = math.sqrt(max(square_sum / count - mean * mean, 0.0))

    return {
        'RMS (V)': rms,
        'Mean (V)': mean,
        'AC RMS (V)': ac_rms,
        'rules': [
            {'type': 'horizontal', 'value': mean, 'label': 'Mean'},
            {'type': 'horizontal', 'value': rms, 'label': 'RMS'},
        ],
    }
