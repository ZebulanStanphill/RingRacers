"""A quiet two-note chime every two seconds for twelve seconds."""
import sys, wave, math, struct
with wave.open(sys.argv[1], 'wb') as out:
    out.setparams((1, 2, 44100, 0, 'NONE', ''))
    for n in range(12 * 44100):
        t = (n % 88200) / 44100
        freq = 880 if t < .25 else 1320
        v = 1800 * math.sin(math.pi * (t % .25) * 4)**2 * math.sin(2 * math.pi * freq * t) if t < .5 else 0
        out.writeframesraw(struct.pack('<h', round(v)))
