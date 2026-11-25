#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile

SAMPLERATE = 1000000


class Capture:
    def __init__(self, channels, idle):
        self.channels = channels
        self.levels = idle
        self.samples = bytearray()

    def hold(self, count):
        self.samples.extend(bytes([self.levels]) * count)

    def set(self, channel, level):
        if level:
            self.levels |= 1 << channel
        else:
            self.levels &= ~(1 << channel)


def uart_example():
    capture = Capture(2, 0b11)
    baud = 9600

    def send(channel, data):
        position = float(len(capture.samples))
        for byte in data:
            bits = [0] + [(byte >> i) & 1 for i in range(8)] + [1]
            for bit in bits:
                capture.set(channel, bit)
                position += SAMPLERATE / baud
                capture.hold(int(round(position)) - len(capture.samples))

    capture.hold(2000)
    send(0, b'Hello from Risetime\r\n')
    capture.hold(3000)
    send(1, b'OK\r\n')
    capture.hold(2000)
    return capture


def i2c_example():
    capture = Capture(2, 0b11)
    scl, sda = 0, 1
    half = 5

    def start():
        capture.set(sda, 1)
        capture.set(scl, 1)
        capture.hold(half)
        capture.set(sda, 0)
        capture.hold(half)
        capture.set(scl, 0)
        capture.hold(half)

    def stop():
        capture.set(sda, 0)
        capture.hold(half)
        capture.set(scl, 1)
        capture.hold(half)
        capture.set(sda, 1)
        capture.hold(half * 4)

    def bit(level):
        capture.set(sda, level)
        capture.hold(half)
        capture.set(scl, 1)
        capture.hold(half * 2)
        capture.set(scl, 0)
        capture.hold(half)

    def byte(value, ack=0):
        for i in range(7, -1, -1):
            bit((value >> i) & 1)
        bit(ack)

    capture.hold(200)
    start()
    byte(0x50 << 1)
    byte(0x00)
    byte(0x10)
    stop()
    capture.hold(300)
    start()
    byte((0x50 << 1) | 1)
    byte(0xCA)
    byte(0xFE, ack=1)
    stop()
    capture.hold(200)
    return capture


def spi_example():
    capture = Capture(4, 0b1000)
    clk, mosi, miso, cs = 0, 1, 2, 3
    half = 4

    def transfer(out_bytes, in_bytes):
        capture.set(cs, 0)
        capture.hold(half * 2)
        for out_byte, in_byte in zip(out_bytes, in_bytes):
            for i in range(7, -1, -1):
                capture.set(mosi, (out_byte >> i) & 1)
                capture.set(miso, (in_byte >> i) & 1)
                capture.hold(half)
                capture.set(clk, 1)
                capture.hold(half)
                capture.set(clk, 0)
            capture.hold(half)
        capture.set(mosi, 0)
        capture.set(miso, 0)
        capture.hold(half)
        capture.set(cs, 1)
        capture.hold(half * 10)

    capture.hold(200)
    transfer([0x9F, 0x00, 0x00, 0x00], [0x00, 0xEF, 0x40, 0x18])
    capture.hold(200)
    transfer([0x03, 0x00, 0x10, 0x00, 0x00], [0x00, 0x00, 0x00, 0x00, 0xA5])
    capture.hold(200)
    return capture


def can_crc15(bits):
    crc = 0
    for bit in bits:
        crc_next = bit ^ ((crc >> 14) & 1)
        crc = (crc << 1) & 0x7FFF
        if crc_next:
            crc ^= 0x4599
    return crc


def can_example():
    capture = Capture(1, 0b1)
    samples_per_bit = 8

    def frame(identifier, data):
        bits = [0]
        bits += [(identifier >> i) & 1 for i in range(10, -1, -1)]
        bits += [0, 0, 0]
        bits += [(len(data) >> i) & 1 for i in range(3, -1, -1)]
        for byte in data:
            bits += [(byte >> i) & 1 for i in range(7, -1, -1)]
        crc = can_crc15(bits)
        bits += [(crc >> i) & 1 for i in range(14, -1, -1)]

        stuffed = []
        run_level, run_length = None, 0
        for bit in bits:
            stuffed.append(bit)
            if bit == run_level:
                run_length += 1
            else:
                run_level, run_length = bit, 1
            if run_length == 5:
                stuffed.append(1 - bit)
                run_level, run_length = 1 - bit, 1

        stuffed += [1, 0, 1]
        stuffed += [1] * 7
        stuffed += [1] * 3

        for bit in stuffed:
            capture.set(0, bit)
            capture.hold(samples_per_bit)

    capture.hold(400)
    frame(0x123, [0xDE, 0xAD, 0xBE, 0xEF])
    capture.hold(400)
    frame(0x456, [0x01])
    capture.hold(400)
    return capture


def i2s_example():
    import math
    capture = Capture(3, 0b000)
    sck, ws, sd = 0, 1, 2
    half = 4
    bits = 16

    words = []
    for n in range(48):
        left = int(12000 * math.sin(2 * math.pi * n / 24)) & 0xFFFF
        right = int(6000 * math.sin(2 * math.pi * n / 12)) & 0xFFFF
        words.append((0, left))
        words.append((1, right))

    capture.hold(200)
    for index, (channel, word) in enumerate(words):
        following = words[index + 1][0] if index + 1 < len(words) else 0
        for bit in range(bits):
            capture.set(sck, 0)
            capture.set(ws, channel if bit < bits - 1 else following)
            capture.set(sd, (word >> (bits - 1 - bit)) & 1)
            capture.hold(half)
            capture.set(sck, 1)
            capture.hold(half)
    capture.set(sck, 0)
    capture.hold(200)
    return capture


def main():
    target = sys.argv[1]
    examples = {
        'uart-hello': uart_example(),
        'i2c-eeprom': i2c_example(),
        'spi-flash': spi_example(),
        'can-frames': can_example(),
        'i2s-audio': i2s_example(),
    }

    for name, capture in examples.items():
        with tempfile.NamedTemporaryFile(suffix='.bin', delete=False) as raw:
            raw.write(capture.samples)
        output = os.path.join(target, name + '.sr')
        if os.path.exists(output):
            os.remove(output)
        subprocess.check_call([
            'sigrok-cli', '-i', raw.name,
            '-I', 'binary:numchannels=%d:samplerate=%d' % (capture.channels, SAMPLERATE),
            '-o', output])
        os.remove(raw.name)


if __name__ == '__main__':
    main()
