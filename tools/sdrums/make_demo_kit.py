#!/usr/bin/env python3
"""Synthesise the demo kit that ships with the repository (own sounds, no third-party samples) and write firmware/sdrums/sdrums_rom_demo.h.

The sounds are made to behave like the samples of an early digital drum machine rather than like an analogue synthesiser: short, dry,
recorded as if from a real kit (a tuned shell plus noise for the snare, a beater click on the kick, hats from many inharmonic partials),
limited to a modest bit depth and bandwidth (about 12 bits, 16-22 kHz) so that they have the slightly gritty character of 12-bit
samplers. Two kits: "Demo" (a tight 80s kit) and "Demo room" (the same drums, longer and looser).

usage: make_demo_kit.py [OUT.h]
"""
import sys, os, numpy as np
from scipy.signal import butter, sosfilt
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from romlib import *
rng = np.random.default_rng(1980)
t = lambda d: np.arange(int(d * FS)) / FS
def lp(x, f, o=2): return sosfilt(butter(o, f, 'low', fs=FS, output='sos'), x)
def hp(x, f, o=2): return sosfilt(butter(o, f, 'high', fs=FS, output='sos'), x)
def bp(x, f1, f2, o=2): return sosfilt(butter(o, [f1, f2], 'band', fs=FS, output='sos'), x)
def noise(n): return rng.standard_normal(n)
def exp_env(tt, tau, attack=0.0008):
    e = np.exp(-tt / tau); a = np.minimum(1.0, tt / attack) if attack > 0 else 1.0; return e * a
def sweep(tt, f0, f1, tau):                                       # sine with an exponential pitch drop
    f = f1 + (f0 - f1) * np.exp(-tt / tau); return np.sin(2 * np.pi * np.cumsum(f) / FS)
def soft(x, g=1.5): return np.tanh(g * x) / np.tanh(g)
def digital(x, bits=12, fs_eff=22050):                            # the early-sampler grit: reduced bandwidth, rounded to `bits`
    x = lp(x, fs_eff * 0.45, 4); q = 2 ** (bits - 1); return np.round(x * q) / q

def kick(long=False):
    tt = t(0.55 if long else 0.40); body = sweep(tt, 175, 52, 0.022) * exp_env(tt, 0.11 if long else 0.075)
    sub = np.sin(2 * np.pi * 48 * tt) * exp_env(tt, 0.16 if long else 0.10, 0.004) * 0.35
    click = bp(noise(len(tt)), 1800, 6500) * exp_env(tt, 0.0035) * 0.45
    return soft(body * 1.0 + sub + click, 1.4)
def snare(long=False):
    tt = t(0.45 if long else 0.30); n = noise(len(tt))
    tone = (np.sin(2 * np.pi * 186 * tt) * exp_env(tt, 0.055) + 0.55 * np.sin(2 * np.pi * 332 * tt) * exp_env(tt, 0.04) + 0.25 * np.sin(2 * np.pi * 512 * tt) * exp_env(tt, 0.03))
    wires = hp(n, 1800) * exp_env(tt, 0.085 if long else 0.060, 0.0004)
    crack = bp(noise(len(tt)), 2500, 9000) * exp_env(tt, 0.006, 0.0002) * 1.2
    return soft(0.8 * tone + 0.95 * wires + crack, 1.2)
def tom(f, long=False):
    tt = t(0.55 if long else 0.40); b = sweep(tt, f * 1.55, f, 0.020) * exp_env(tt, 0.13 if long else 0.095)
    skin = bp(noise(len(tt)), 700, 4000) * exp_env(tt, 0.012) * 0.30
    return soft(b + skin + 0.25 * np.sin(2 * np.pi * f * 1.5 * tt) * exp_env(tt, 0.05), 1.3)
def rim():
    tt = t(0.12); a = np.sin(2 * np.pi * 1700 * tt) * exp_env(tt, 0.006, 0.0002) + 0.7 * np.sin(2 * np.pi * 480 * tt) * exp_env(tt, 0.010, 0.0002)
    return soft(a + bp(noise(len(tt)), 2000, 7000) * exp_env(tt, 0.004, 0.0002) * 0.8, 1.2)
def clap(long=False):
    tt = t(0.42 if long else 0.30); out = np.zeros(len(tt)); n = bp(noise(len(tt)), 900, 3600, 3)
    for k, d in enumerate([0, 0.011, 0.023, 0.034]):                      # four close hits, the last one carries the tail
        i = int(d * FS); e = exp_env(tt[:len(tt) - i], 0.0045 if k < 3 else (0.11 if long else 0.075), 0.0004); out[i:] += n[:len(tt) - i] * e * (0.8 if k < 3 else 1.0)
    return soft(out * 1.2, 1.2)
def cowbell():
    tt = t(0.45); sq = lambda f: np.sign(np.sin(2 * np.pi * f * tt)); x = (sq(540) + sq(800.0)) * 0.5
    x = bp(x, 450, 2600, 2) * (0.7 * exp_env(tt, 0.012) + 0.3 * exp_env(tt, 0.16)); return soft(x * 1.5, 1.2)
HAT_HZ = [2000.0, 3010.0, 3640.0, 5190.0, 5350.0, 8000.0, 9420.0, 11650.0]
def metal(tt, rnd=True): return sum(np.sign(np.sin(2 * np.pi * f * 1.03 ** (i % 3) * tt + (rng.random() * 6 if rnd else 0))) for i, f in enumerate(HAT_HZ)) / len(HAT_HZ)
def hat(closed=True, long=False):
    tt = t(0.11 if closed else (0.65 if long else 0.45)); m = hp(metal(tt) + 0.3 * noise(len(tt)), 6500 if closed else 5200, 3)
    e = exp_env(tt, 0.022 if closed else 0.18, 0.0003); return soft(m * e * 1.6, 1.2)
def cymbal(long=False):
    tt = t(1.5 if long else 1.0); m = hp(metal(tt) + 0.5 * noise(len(tt)), 3800, 3); e = exp_env(tt, 0.55 if long else 0.34, 0.0008) + 0.25 * exp_env(tt, 0.05, 0.0002)
    return soft(m * e * 1.3, 1.2)
def claves():
    tt = t(0.12); return soft(np.sin(2 * np.pi * 2450 * tt) * exp_env(tt, 0.012, 0.0001) + 0.3 * np.sin(2 * np.pi * 3600 * tt) * exp_env(tt, 0.006, 0.0001), 1.2)
def maracas():
    tt = t(0.14); n = hp(noise(len(tt)), 4500, 3); e = np.minimum(1.0, tt / 0.012) * np.exp(-tt / 0.040); return soft(n * e * 1.5, 1.2)
def conga(f, long=False):
    tt = t(0.45 if long else 0.32); b = sweep(tt, f * 1.18, f, 0.012) * exp_env(tt, 0.085 if long else 0.060, 0.0005)
    slap = bp(noise(len(tt)), 1200, 5000) * exp_env(tt, 0.007, 0.0002) * 0.45
    return soft(b + slap + 0.2 * np.sin(2 * np.pi * f * 2.3 * tt) * exp_env(tt, 0.02), 1.3)

def kit(long):
    s = [kick(long), snare(long), tom(95, long), tom(135, long), tom(190, long), rim(), clap(long), cowbell(), hat(True), hat(False, long), cymbal(long),
         claves(), maracas(), conga(190, long), conga(250, long), conga(330, long)]
    out = []
    for i, x in enumerate(s):
        x = digital(x, 12, 22050 if INST[i] in ('BD', 'LT', 'MT', 'HT', 'LC', 'MC', 'HC') else 32000)
        out.append(to_i16(condition(x, 0.9 if INST[i] not in ('CY', 'OH', 'CH', 'MA') else 0.7)))
    return out

if __name__ == '__main__':
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', '..', 'firmware', 'sdrums', 'sdrums_rom_demo.h')
    sends = [DEFAULT_SEND.get(n, 0.0) for n in INST]
    nbytes = write_header(path, [('Demo', kit(False), sends), ('Demo room', kit(True), sends)], 'DEMO',
                          'Demo drum kits for the sampled drum machine: synthesised by tools/sdrums/make_demo_kit.py (own sounds, no third-party samples).')
    print(f'wrote {path}: 2 kits, {nbytes/1024:.0f} KB of sample data')
