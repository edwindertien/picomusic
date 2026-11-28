#!/usr/bin/env python3
"""
DSP / ROM tests for the Furby (REAL firmware sources through probe.cpp; the shipped ROM is checked as data).

  1. the shipped ROM (firmware/furby/furby_rom.h): header, offsets, names, decode ranges, stable lattice for every frame
  2. the ROM format: quantisation errors of the packer (gain, pitch, reflection coefficients)
  3. the engine's lattice voice against an ANALYTIC model: the long-term spectrum of the firmware output, sampled at the
     harmonics of a low monotone, must follow  1/A(z) of the stored frame x de-emphasis x pulse shape x output interpolation,
     for FORM = 0 and for the formant shift knob at -6, +6 semitones (every resonance moves by the same ratio)
  4. ensemble and level sanity of the full chain
"""
import os, re, sys, numpy as np
from dsp_common import *
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
import rom_format as R
fails = 0
def check(c, msg):
    global fails
    if not c: fails += 1; print('  FAIL:', msg)

# ---------------------------------------------------------------- 1. the shipped ROM
print('shipped ROM')
src = open(os.path.join(HERE, '..', 'src', 'furby_rom.h')).read()
# (stage.sh replaced stage/furby_rom.h by the test ROM, but ../src still holds the file the firmware ships with)
check('FURBY_LAT_HZ       11025' in src and 'FURBY_HOP          110' in src and 'FURBY_ORDER        12' in src, 'ROM header constants')
units = [(m.group(1), int(m.group(2)), int(m.group(3))) for m in re.finditer(r'\{ "([^"]+)", (\d+), (\d+) \},', src)]
nU = int(re.search(r'FURBY_N_UNITS\s+(\d+)', src).group(1)); check(len(units) == nU and nU > 0, 'unit count %d vs %d' % (len(units), nU))
blob_txt = src[src.index('FURBY_FRAMES['):]; blob = bytes(int(x) for x in re.findall(r'\b(\d{1,3}),', blob_txt[blob_txt.index('{'):]))
segs = [tuple(int(x) for x in m.groups()) for m in re.finditer(r'\{ (\d+), (\d+), (\d+), (\d+), (\d+) \},', src[src.index('FURBY_SEGS['):])]
check(len(segs) == int(re.search(r'FURBY_N_SEGS\s+(\d+)', src).group(1)) and len(segs) >= nU, 'syllable table: %d syllables for %d units' % (len(segs), nU))
check(all(0 <= u < nU and st >= 0 and n > 0 and st + n <= units[u][2] for u, st, n, i, of in segs), 'every syllable lies inside its unit')
check(all(sorted(s[3] for s in segs if s[0] == u) == list(range(len([s for s in segs if s[0] == u]))) for u in range(nU)) and len({s[0] for s in segs}) == nU, 'every unit has numbered syllables 0..n-1')
nb = int(re.search(r'FURBY_ROM_BYTES = (\d+)', src).group(1)); check(len(blob) == nb, 'ROM size %d vs %d' % (len(blob), nb))
check(len({n for n, _, _ in units}) == nU, 'unit names are unique'); check(all(len(n) <= 15 for n, _, _ in units), 'names <= 15 chars')
off = 0; bad = 0
for n, f, fr in units:
    if f != off or fr < 2: bad += 1
    off += fr * R.FRAME_BYTES
check(bad == 0 and off == nb, 'units are contiguous and cover the ROM exactly (%d bad)' % bad)
g = np.frombuffer(blob, dtype=np.uint8).reshape(-1, R.FRAME_BYTES)
k = g[:, 3:].astype(np.int8).astype(float)
check(np.abs(k).max() <= 127 and (g[:, 1] >= 20).all() and (g[:, 1] <= 230).all(), 'pitch codes within 50 Hz * 2^(20/48)..2^(230/48) and k codes in range (max |k code| %d, pitch codes %d..%d)' % (np.abs(k).max(), g[:, 1].min(), g[:, 1].max()))
check((np.abs(np.sin(k * np.pi / 2 / 127)) < 1).all(), 'every reflection coefficient has |k| < 1 (lattice stable)')
print('  %d units, %d frames, %.1f KB, %s' % (nU, len(g), nb / 1024, 'DEMO ROM' if 'FURBY_ROM_DEMO     1' in src else 'user ROM'))

# ---------------------------------------------------------------- 2. packer round-trip
print('ROM format quantisation')
rng = np.random.default_rng(3)
gs = 10 ** rng.uniform(-4.0, -0.5, 500); fs = 50 * 2 ** rng.uniform(0.5, 4.5, 500); ks = np.tanh(rng.normal(0, 1.2, 500)) * 0.995
eg = np.abs(20 * np.log10(np.array([R.dq_gain(R.q_gain(x)) for x in gs]) / gs)).max()
ef = np.abs(12 * np.log2(np.array([R.dq_f0(R.q_f0(x)) for x in fs]) / fs)).max()
ek = np.abs(np.array([R.dq_k(R.q_k(x)) for x in ks]) - ks).max()
print('  gain error %.2f dB max, pitch %.3f st max, k %.4f max' % (eg, ef, ek))
check(eg <= 0.18, 'gain step 0.35 dB -> error <= 0.175 dB'); check(ef <= 0.13, 'pitch step 1/4 st -> error <= 0.125 st'); check(ek <= 0.0125, 'k error <= 0.0124')
F = [[0.1, 220.0, 0.8, np.linspace(-.9, .9, 12)]] * 3
F2 = R.unpack_unit(R.pack_unit(F)); check(len(F2) == 3 and abs(F2[0][2] - 0.8) < 0.003, 'pack/unpack round trip')

# ---------------------------------------------------------------- 3. the lattice voice against the analytic model
print('lattice voice vs analytic LPC envelope (test ROM: steady "ah")')
build()
def test_rom_frame():
    t = open(os.path.join(HERE, 'stage', 'furby_rom.h')).read(); body = t[t.index('FURBY_FRAMES['):]; body = body[body.index('{'):]
    return R.unpack_unit(bytes(int(x) for x in re.findall(r'\b(\d{1,3}),', body))[:R.FRAME_BYTES])[0]
fr = test_rom_frame(); kk = fr[3]
a = np.array([1.0])
for ki in kk: a = np.r_[a, 0] + ki * np.r_[0, a[::-1]]
def model(f, ratio):
    """analytic magnitude (dB) at frequencies f for formant ratio `ratio`"""
    lat = 11025.0 * ratio; w = 2 * np.pi * f / lat; z = np.exp(-1j * w)
    A = sum(a[i] * z ** i for i in range(len(a)))
    de = 1 / (1 - 0.95 * z)
    pulse = 0.18 * z ** 0 + 0.64 * z + 0.18 * z ** 2                      # soft 3-tap pulse (lattice rate)
    interp = np.sinc(f / lat) ** 2                                          # linear interpolation up to the audio rate
    return 20 * np.log10(np.abs(pulse * de / A) * interp + 1e-12)
def measure(form_knob, f0=80.0):
    mono = 0     # MONO knob value whose frequency is closest to f0
    setup = ("set emix 0\nset jitter 0\nset vib 0\nset atk 0\nset breath 0\nset buzz 127\nset flat 127\nset mono 0\nset bright 32\nset speed 64\n"
             "set pitch 64\nset form %d\nset vol 127\non 10\nskip 20000\nrun 176400\nwrite /tmp/furby_dsp.raw\n" % form_knob)
    out = probe("patch 0\n" + setup); assert "ERR" not in out, out; d = read_stereo('/tmp/furby_dsp.raw')[:, 0]
    return d
res = {}
for knob, name in ((64, '0 st'), (64 - 32, '-6 st'), (64 + 32, '+6 st')):
    d = measure(knob); ratio = 2 ** ((knob - 64) * (12.0 / 63.0) / 12.0)
    n = len(d); w = np.hanning(n); S = np.abs(np.fft.rfft(d * w)); f = np.fft.rfftfreq(n, 1 / FS)
    f0 = 80.0; harm = np.arange(1, int(4300 / f0)); hf = harm * f0
    meas = np.array([20 * np.log10(S[(np.abs(f - h) < 8)].max() + 1e-9) for h in hf])
    mod = model(hf, ratio)
    # harmonics well above the noise floor of the voiced excitation (0.12 of noise is mixed into every voiced frame): within 30 dB of the peak
    sel = (hf > 150) & (mod > mod.max() - 30); off = np.mean(meas[sel] - mod[sel]); err = np.sqrt(np.mean((meas[sel] - mod[sel] - off) ** 2))
    pk_meas = hf[sel][np.argmax(meas[sel])]; pk_mod = hf[sel][np.argmax(mod[sel])]
    print('  formant %s (ratio %.3f): rms error %.2f dB over the %d strongest harmonics; strongest harmonic %d Hz (model %d Hz)' % (name, ratio, err, sel.sum(), pk_meas, pk_mod))
    check(err < 1.5, 'lattice output follows the analytic envelope (rms %.2f dB)' % err)
    check(abs(pk_meas - pk_mod) <= 2 * f0, 'strongest harmonic where the model says (%d vs %d)' % (pk_meas, pk_mod))
    res[name] = off

# ---------------------------------------------------------------- 4. chain level / ensemble
print('chain')
probe("patch 0\nset gate 127\nset atk 0\nset emix 0\nset vol 127\non 10\nskip 20000\nrun 44100\nwrite /tmp/furby_c1.raw\n"); d1 = read_stereo('/tmp/furby_c1.raw')
probe("patch 0\nset gate 127\nset atk 0\nset emix 127\nset edepth 127\nset vol 127\non 10\nskip 20000\nrun 44100\nwrite /tmp/furby_c2.raw\n"); d2 = read_stereo('/tmp/furby_c2.raw')
check(np.abs(d1[:, 0] - d1[:, 1]).max() == 0, 'ensemble off: left == right')
check(np.abs(d2[:, 0] - d2[:, 1]).max() > 100, 'ensemble on: stereo')
r1, r2 = np.sqrt(np.mean(d1[:, 0] ** 2)), np.sqrt(np.mean(d2[:, 0] ** 2)); print('  rms dry %.0f, ensemble %.0f (%.1f dB)' % (r1, r2, 20 * np.log10(r2 / r1)))
check(abs(20 * np.log10(r2 / r1)) < 3.0, 'ensemble keeps the level within 3 dB')

# ---------------------------------------------------------------- 5. choir mode: the key sets the pitch
print('choir mode')
def f0_of(setup):
    out = probe("patch 7\n" + setup + "run 44100\nwrite /tmp/furby_pc.raw\n"); assert "ERR" not in out, out
    x = read_stereo('/tmp/furby_pc.raw')[:, 0].astype(float); x = x[len(x) // 4: len(x) // 4 + 8192]
    x -= x.mean(); ac = np.correlate(x, x, 'full')[len(x) - 1:]; lo, hi = int(FS / 900), int(FS / 90)
    seg = ac[lo:hi]; lag = lo + int(np.argmax(seg >= 0.9 * seg.max()))   # first strong peak, not an octave below
    lag = lo + int(np.argmax(ac[lo + int(np.argmax(seg >= 0.9 * seg.max())) - 3: lo + int(np.argmax(seg >= 0.9 * seg.max())) + 4])) + int(np.argmax(seg >= 0.9 * seg.max())) - 3; return FS / lag
base = "set emix 0\nset jitter 0\nset vib 0\nset atk 0\nset gate 127\nset flat 127\nset pitch 64\nset vol 127\nset mono 0\nset bank 0\n"
for note, hz in ((57, 220.0), (69, 440.0), (81, 880.0)):
    f = f0_of(base + "on %d\nskip 22050\n" % note); err = 1200 * np.log2(f / hz)
    print('  key %d: %.1f Hz (wanted %.1f, %+.0f cents)' % (note, f, hz, err)); check(abs(err) < 40, 'choir key %d plays at %.0f Hz (got %.1f)' % (note, hz, f))
f = f0_of(base + "set pitch 88\non 69\nskip 22050\n"); want = 440 * 2 ** ((88 - 64) * (24.0 / 63.0) / 12.0)
check(abs(1200 * np.log2(f / want)) < 60, 'PITCH still transposes in choir mode (%.1f Hz, wanted %.1f)' % (f, want))
# ---------------------------------------------------------------- 6. circuit bender
print('circuit bender')
def env(setup):
    out = probe("patch 0\n" + setup + "run 264600\nwrite /tmp/furby_gl.raw\n"); assert "ERR" not in out, out
    x = read_stereo('/tmp/furby_gl.raw')[:, 0].astype(float); n = len(x) // 2205 * 2205
    return x, np.sqrt((x[:n].reshape(-1, 2205) ** 2).mean(axis=1))
base = "set emix 0\nset gate 127\nset atk 0\nset vol 110\nset flat 127\nset mono 20\n"
x0, e0 = env(base + "set bender 127\nbend 0\non 10\n")
x1, e1 = env(base + "set bender 127\nbend 8191\non 10\n")
print('  rms variation over 6 s: clean %.2f, bent %.2f; peak bent %d' % (e0.std() / e0.mean(), e1.std() / e1.mean(), np.abs(x1).max()))
check(np.isfinite(x1).all() and np.abs(x1).max() < 32000, 'bent output finite and inside the limiter')
check(e1.std() / e1.mean() > 3 * max(e0.std() / e0.mean(), 0.02), 'a bent wheel at BNDR 127 makes the level fluctuate (faults happen)')
x2, e2 = env(base + "set bender 0\nbend 8191\non 10\n")
check(e2.std() / e2.mean() < 0.1, 'BNDR 0: the wheel only bends the pitch, no glitches')
print('DSP TESTS: %s (%d failures)' % ('FAIL' if fails else 'PASS', fails))
sys.exit(1 if fails else 0)
