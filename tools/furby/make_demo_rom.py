#!/usr/bin/env python3
"""
make_demo_rom.py -- the ROM that ships with the repository: synthetic vowels and a few simple sounds, built from the
choir's own vowel table. No third-party audio, so it is safe in a public repository and lets the firmware build
and run (and be tested) without any Furby material.   python3 tools/furby/make_demo_rom.py
"""
import os, sys
import numpy as np
from scipy.signal import lfilter
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import furbylpc as L
import rom_format as R

VOW = {   # f1..f4 (Hz) tenor-ish
    'AH': (650, 1080, 2650, 2900), 'EH': (400, 1700, 2600, 3200), 'EE': (290, 1870, 2800, 3250),
    'OH': (400, 800, 2600, 2800), 'OO': (350, 600, 2700, 2900)}
BW = (80, 90, 120, 130)

def vowel(f, dur, f0_a, f0_b, formants_b=None, seed=0):
    """glottal pulses through a 4-resonator cascade, optional glide to a second vowel and a pitch glide"""
    rng = np.random.default_rng(seed); N = int(dur * L.SR); t = np.arange(N) / N
    f0 = f0_a * (f0_b / f0_a) ** t; ph = np.cumsum(f0 / L.SR) % 1.0
    pulse = (np.diff(np.r_[0, ph]) < 0).astype(float) * np.sqrt(L.SR / f0)
    x = pulse + 0.02 * rng.standard_normal(N)
    out = np.zeros(N); seg = 256
    for s in range(0, N, seg):
        a = t[s]
        fr = np.array(f) if formants_b is None else (1 - a) * np.array(f) + a * np.array(formants_b)
        y = x[s:s + seg]
        for hz, bw in zip(fr, BW):
            r = np.exp(-np.pi * bw / L.SR); th = 2 * np.pi * hz / L.SR
            y = lfilter([1 - r], [1, -2 * r * np.cos(th), r * r], y)   # (zi omitted: units are short, fine)
        out[s:s + seg] = y
    env = np.minimum(1, np.minimum(np.arange(N) / (0.03 * L.SR), (N - np.arange(N)) / (0.08 * L.SR)))
    return out * env

def main():
    units = []
    for i, (n, f) in enumerate(VOW.items()):
        units.append((n, vowel(f, 0.7, 180, 170, seed=i)))
    units += [('AH_OH', vowel(VOW['AH'], 0.8, 200, 200, VOW['OH'], 7)), ('EE_OO', vowel(VOW['EE'], 0.8, 250, 220, VOW['OO'], 8)),
              ('OH_EE', vowel(VOW['OH'], 0.8, 160, 240, VOW['EE'], 9)), ('RISE_AH', vowel(VOW['AH'], 0.6, 150, 330, None, 10)),
              ('FALL_EH', vowel(VOW['EH'], 0.6, 320, 160, None, 11)), ('WAH', vowel(VOW['OO'], 0.5, 220, 220, VOW['AH'], 12))]
    out = []
    for n, y in units:
        y = y / (np.abs(y).max() + 1e-9) * 0.5
        F = L.analyse(y); L.fit_gain(F, y); L.normalise(F, L.synth(F)); F = L.trim_silence(F)
        out.append((n, R.pack_unit(F)))
    dst = os.path.join(HERE, '..', '..', 'firmware', 'furby', 'furby_rom.h')
    R.write_header(dst, out, demo=True, lat_hz=L.SR, hop=L.HOP, order=L.ORDER)
    print('demo ROM: %d units, %.1f KB -> %s' % (len(out), sum(len(b) for _, b in out) / 1024, dst))

if __name__ == '__main__': main()
