def measure(data, samplerate):
    return {
        'Samples': len(data),
        'Duration (s)': len(data) / samplerate if samplerate else 0.0,
    }
