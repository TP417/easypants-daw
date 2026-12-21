"""Generate the stereo shaker loop for Night Ferry from seeded noise."""
from array import array
from math import exp
from random import Random
import sys
import wave

random = Random(917)
rate = 48000
mix = [0.] * (rate * 8 * 2)
for step in range(64):
    if step % 8 in (0, 6):
        continue
    start = round(rate * (step * .125 + .012 * (step % 2) + random.uniform(-.004, .004)))
    level = (.021, .044, .027, .032)[step % 4] * random.uniform(.8, 1.)
    for side in range(2):
        prev = band = 0
        gain = level * (1 if side == 0 else .65)
        for n in range(4800):
            white = random.uniform(-1, 1)
            band += .77 * (white - prev - band)
            prev = white
            env = (1 - exp(-n / 107)) * exp(-n / 730)
            mix[(start + n) * 2 + side] += band * env * gain
samples = array('h', (round(32767 * x) for x in mix))
if sys.byteorder != 'little':
    samples.byteswap()
with wave.open(sys.argv[1], 'wb') as wav:
    wav.setparams((2, 2, rate, 0, 'NONE', 'uncompressed'))
    wav.writeframes(samples.tobytes())
