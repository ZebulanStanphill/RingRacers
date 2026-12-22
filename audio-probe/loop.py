"""Render an original 32-second music loop as mono PCM."""

import math
import sys
import wave
from array import array

RATE = 44100
SECONDS = 32
BEAT = 0.5
CHORDS = (
    (48, 55, 59, 64), (45, 52, 55, 60),
    (41, 48, 52, 55), (43, 50, 55, 59),
    (52, 55, 60, 62), (45, 52, 57, 64),
    (41, 48, 55, 57), (43, 50, 53, 59),
)
MELODIES = (
    (72, 76, 74, 71), (69, 72, 76, 74),
    (72, 69, 67, 69), (71, 74, 79, 76),
    (76, 79, 81, 79), (76, 72, 69, 72),
    (74, 77, 76, 72), (71, 74, 72, 67),
)


def add_note(mix, start, duration, pitch, level, attack, release, harmonics):
    first = round(start * RATE)
    count = round(duration * RATE)
    radians_per_sample = math.tau * 440 * 2 ** ((pitch - 69) / 12) / RATE
    attack_samples = round(attack * RATE)
    release_samples = round(release * RATE)
    for i in range(count):
        ramp = min(1, i / attack_samples, (count - 1 - i) / release_samples)
        envelope = (1 - math.cos(math.pi * ramp)) / 2
        phase = radians_per_sample * i
        tone = sum(weight * math.sin(partial * phase) for partial, weight in harmonics)
        mix[(first + i) % len(mix)] += level * envelope * tone


def render(path):
    mix = [0.0] * (RATE * SECONDS)
    pad = ((1, 1), (2, 0.12))
    pluck = ((1, 1), (2, 0.21), (3, 0.07))

    for section, (chord, melody) in enumerate(zip(CHORDS, MELODIES)):
        start = section * 8 * BEAT
        for pitch in chord:
            add_note(mix, start - 0.35, 4.7, pitch, 0.011, 0.8, 0.85, pad)
        for beat, voice in enumerate((0, 2, 1, 3, 0, 1, 2, 3)):
            add_note(mix, start + beat * BEAT, 0.7, chord[voice] + 12,
                     0.022, 0.045, 0.53, pluck)
        for beat, pitch in zip((0.5, 2.5, 4, 6.5), melody):
            add_note(mix, start + beat * BEAT, 1.05, pitch, 0.039,
                     0.075, 0.76, pluck)

    pcm = array("h", (round(sample * 32767) for sample in mix))
    if sys.byteorder == "big":
        pcm.byteswap()
    with wave.open(path, "wb") as output:
        output.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        output.writeframes(pcm.tobytes())


if __name__ == "__main__":
    render(sys.argv[1])
