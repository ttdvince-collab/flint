import math
import struct
import sys
import wave

RATE = 44100
NOTES = [(523.25, 0.18), (659.25, 0.18), (783.99, 0.18), (1046.5, 0.5), (783.99, 0.18), (1046.5, 0.8)]


def tone(frequency, seconds):
    frames = []
    count = int(RATE * seconds)
    for i in range(count):
        t = i / RATE
        envelope = min(1.0, i / 400) * math.exp(-3.2 * t / seconds)
        value = math.sin(2 * math.pi * frequency * t) + 0.35 * math.sin(4 * math.pi * frequency * t)
        sample = int(9000 * envelope * value)
        frames.append(struct.pack("<hh", sample, sample))
    return b"".join(frames)


def main():
    with wave.open(sys.argv[1], "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(b"".join(tone(f, s) for f, s in NOTES))


main()
