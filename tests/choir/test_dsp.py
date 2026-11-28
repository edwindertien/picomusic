"""DSP tests for the choir: drives the REAL engine through host_test/probe.cpp and measures the result."""
import sys, os, numpy as np
from scipy import signal
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dsp_common import *
build(); fails = 0
def check(name, cond, detail=''):
    global fails
    if not cond: fails += 1
    print(f"  [{'ok' if cond else 'FAIL'}] {name} {detail}")
BASE = "patch 0\nset talk 0\nset emix 0\nset atk 0\nset det 0\nset vib 0\nset sub 0\nset breath 0\nset buzz 127\nset vol 127\n"
TAB, TRIM = load_table(), load_trims()
VOW = 'aeiou'

print("== PolyBLEP saw vs naive saw: inharmonic (alias) energy across the range ==")
N = 1 << 16
def alias_db(f0, naive):
    probe(f"rawsaw {f0} {N} {int(naive)} /tmp/s.f32\n"); x = np.fromfile('/tmp/s.f32', dtype=np.float32).astype(float)
    X = np.abs(np.fft.rfft(x * np.hanning(N))) ** 2; fr = np.fft.rfftfreq(N, 1 / FS)
    k = np.round(fr / f0); harm = np.abs(fr - k * f0) < 3 * FS / N * 2
    return 10 * np.log10(X[~harm].sum() / X[harm].sum())
worst_gain = 99
for f0, nm in ((261.63, 'C4'), (523.25, 'C5'), (1046.5, 'C6'), (2093.0, 'C7')):
    an, ab = alias_db(f0, True), alias_db(f0, False); worst_gain = min(worst_gain, an - ab)
    print(f"      {nm}: naive {an:6.1f} dB   PolyBLEP {ab:6.1f} dB   ({an - ab:4.1f} dB better)")
check("PolyBLEP is >= 15 dB cleaner than a naive saw at every pitch from C4 to C7", worst_gain >= 15)

print("\n== formant bank: engine impulse response vs the analytic design (all 4 voice types x 5 vowels) ==")
NIMP = 1 << 15; fr = np.fft.rfftfreq(NIMP, 1 / FS); sel = (fr > 80) & (fr < 6000)
worst = 0; worst_where = ''
for vt, vk in enumerate((0, 42.333, 84.667, 127)):
    vkn = int(round(vk))
    for w in range(5):
        wk = int(round(w * 127 / 4))
        out = probe(f"patch 0\nset talk 0\nset size 64\nset bw 64\nset voice {vkn}\nset vowel {wk}\nformimp {NIMP} /tmp/h.f32\nformants\n")
        h = np.fromfile('/tmp/h.f32', dtype=np.float32).astype(float); H = np.fft.rfft(h)
        hz, lin, bw = expected_bank(TAB, TRIM, vkn, wk)
        Hx = bank_response(hz, lin, bw, fr)
        mask = sel & (np.abs(Hx) > 0.03 * np.abs(Hx).max())                # skip the deep valleys where a dB ratio is meaningless
        err = np.abs(20 * np.log10(np.abs(H[mask]) / np.abs(Hx[mask])))
        if err.max() > worst: worst, worst_where = err.max(), f"voice {vt} vowel {VOW[w]}"
print(f"      largest deviation of the engine's response from the analytic design: {worst:.2f} dB ({worst_where})")
check("formant bank matches the analytic response within 0.5 dB everywhere that matters", worst < 0.5)

print("\n== formant peaks land where the table says (alto, size knob moves them) ==")
for w, (f1, f2) in zip(range(5), ((800, 1150), (400, 1600), (350, 1700), (450, 800), (325, 700))):
    probe(f"patch 0\nset talk 0\nset size 64\nset bw 64\nset voice 85\nset vowel {int(round(w * 127 / 4))}\nformimp {NIMP} /tmp/h.f32\n")
    H = np.abs(np.fft.rfft(np.fromfile('/tmp/h.f32', dtype=np.float32).astype(float))); pk, _ = signal.find_peaks(H[(fr > 100) & (fr < 4000)], prominence=0.02 * H.max()); fp = fr[(fr > 100) & (fr < 4000)][pk]
    near = lambda f: np.min(np.abs(fp - f)) / f if len(fp) else 9
    check(f"vowel {VOW[w]}: a peak within 6% of F1 {f1} Hz and F2 {f2} Hz", near(f1) < 0.06 and near(f2) < 0.06, f"peaks at {np.round(fp[:5]).astype(int)}")
probe("patch 0\nset talk 0\nset voice 85\nset vowel 0\nset size 64\nformimp 32768 /tmp/h0.f32\nset size 127\nformimp 32768 /tmp/h1.f32\n")
H0, H1 = [np.abs(np.fft.rfft(np.fromfile(f'/tmp/h{i}.f32', dtype=np.float32).astype(float))) for i in (0, 1)]
b = (fr > 300) & (fr < 1500); f0p, f1p = fr[b][np.argmax(H0[b])], fr[b][np.argmax(H1[b])]
check("size +6 semitones moves the first formant up by about a factor 1.41", abs(f1p / f0p - 2 ** 0.5) < 0.05, f"{f0p:.0f} -> {f1p:.0f} Hz")

print("\n== bandwidth knob: the -3 dB width of the first formant (vowel a, alto, 800 Hz) ==")
def width3(bwk):
    probe(f"patch 0\nset talk 0\nset voice 85\nset vowel 0\nset bw {bwk}\nformimp 65536 /tmp/h.f32\n"); f = np.fft.rfftfreq(65536, 1 / FS)
    H = np.abs(np.fft.rfft(np.fromfile('/tmp/h.f32', dtype=np.float32).astype(float))); b = (f > 600) & (f < 1000); pk = H[b].max(); above = f[b][H[b] > pk / np.sqrt(2)]
    return above.max() - above.min()
w0, w1, w2 = width3(0), width3(64), width3(127)
print(f"      -3 dB width: bw 0 -> {w0:.0f} Hz, 64 -> {w1:.0f} Hz, 127 -> {w2:.0f} Hz")
check("bandwidth knob scales the width by 0.5x .. 2x (ratio 4 end to end)", 3.0 < w2 / w0 < 5.0 and w0 < w1 < w2)

print("\n== loudness balance: every vowel equally loud (trims), over each voice type's singing range ==")
RANGE = {0: (36, 43, 48, 55), 1: (48, 55, 60, 67), 2: (55, 62, 67, 72), 3: (60, 67, 74, 81)}
def vrms(vt, w):
    vkn = int(round((0, 42.333, 84.667, 127)[vt])); acc = []
    for n in RANGE[vt]: acc.append(sustained_rms(BASE + f"set ensmix 0\nset voice {vkn}\nset vowel {int(round(w * 127 / 4))}\n".replace("ensmix", "emix"), n, skip=8000, run=22050) ** 2)
    return np.sqrt(np.mean(acc))
allr = np.array([[vrms(vt, w) for w in range(5)] for vt in range(4)])
tgt = np.sqrt(np.mean(allr ** 2)); dbm = 20 * np.log10(allr / tgt)
for vt, nm in enumerate(('bass', 'tenor', 'alto', 'soprano')): print(f"      {nm:8}", '  '.join(f"{VOW[w]} {dbm[vt, w]:+5.2f}" for w in range(5)), " dB")
check("all 20 voice type / vowel combinations within 1.5 dB of the mean", np.abs(dbm).max() < 1.5, f"worst {np.abs(dbm).max():.2f} dB")
check("...and the voice types are balanced against each other (mean of each within 1 dB)", np.abs(20 * np.log10(np.sqrt(np.mean(allr ** 2, axis=1)) / tgt)).max() < 1.0)

print("\n== breath: noise through the same formants (whisper) ==")
probe(BASE + "set buzz 0\nset breath 127\nset voice 85\nset vowel 64\nset tilt 127\non 60\nskip 8000\nrun 441000\nwrite /tmp/w.raw\nformimp 32768 /tmp/hw.f32\n")
x = read_stereo('/tmp/w.raw')[:, 0]; f, P = signal.welch(x, FS, nperseg=8192)
hw = np.abs(np.fft.rfft(np.fromfile('/tmp/hw.f32', dtype=np.float32).astype(float))); Hi = np.interp(f, fr, hw) ** 2
b = (f > 150) & (f < 5500); c = np.corrcoef(np.log10(P[b]), np.log10(Hi[b]))[0, 1]
print(f"      log-spectrum correlation of the whispered note with the formant response: {c:.3f}")
check("whisper's spectrum follows the vowel's formant response (r > 0.97)", c > 0.97)
pk, _ = signal.find_peaks(P[(f > 100) & (f < 4000)], prominence=0.003 * P.max()); fp = f[(f > 100) & (f < 4000)][pk]
print(f"      whisper peaks (vowel i, alto): {np.round(fp).astype(int)} Hz (table: 350, 1700)")
check("a whispered 'i' shows the F1 and F2 peaks", any(abs(p - 350) < 60 for p in fp) and any(abs(p - 1700) < 150 for p in fp))

print("\n== brightness (source tilt) and pitch ==")
def hf_ratio(tilt):
    probe(BASE + f"set tilt {tilt}\nset voice 100\nset vowel 0\non 60\nskip 8000\nrun 44100\nwrite /tmp/t.raw\n"); x = read_stereo('/tmp/t.raw')[:, 0]
    f, P = signal.welch(x, FS, nperseg=4096); return 10 * np.log10(P[(f > 3000) & (f < 8000)].sum() / P[(f > 100) & (f < 1500)].sum())
tl, th = hf_ratio(10), hf_ratio(127); check("brightness opens the highs by more than 6 dB", th - tl > 6, f"{tl:.1f} -> {th:.1f} dB")
def f0_of(note, extra=""):
    probe(BASE + extra + f"on {note}\nskip 8000\nrun 22050\nwrite /tmp/p.raw\n"); x = read_stereo('/tmp/p.raw')[:, 0]; x = x - x.mean()
    ac = np.correlate(x, x, 'full')[len(x) - 1:]; lo = int(FS / 700); k = lo + np.argmax(ac[lo:int(FS / 60)]); return FS / k
for n in (45, 57, 69):
    want = 440 * 2 ** ((n - 69) / 12); got = f0_of(n); check(f"note {n}: fundamental {want:.1f} Hz", abs(got / want - 1) < 0.01, f"measured {got:.1f}")
got = f0_of(57, "set sub 127\n"); check("sub octave does not change the perceived period of the main saw", abs(got / 220 - 1) < 0.01 or abs(got / 110 - 1) < 0.01, f"{got:.1f}")

print("\n== ensemble ==")
CH = "set voice 85\nset vowel 0\n"
probe(BASE + CH + "set emix 0\non 55\non 62\nskip 30000\nrun 22050\nwrite /tmp/e0.raw\n"); e0 = read_stereo('/tmp/e0.raw')
check("mix 0: left == right exactly", np.array_equal(e0[:, 0], e0[:, 1]))
probe(BASE + CH + "set emix 127\nset edepth 127\nset eshim 127\non 55\non 62\nskip 30000\nrun 88200\nwrite /tmp/e1.raw\n"); e1 = read_stereo('/tmp/e1.raw')
c = np.corrcoef(e1[:, 0], e1[:, 1])[0, 1]; lvl = 20 * np.log10(np.sqrt(np.mean(e1 ** 2)) / np.sqrt(np.mean(e0 ** 2)))
print(f"      full ensemble: L/R correlation {c:.3f}, level vs dry {lvl:+.2f} dB")
check("full ensemble decorrelates L and R", c < 0.97)
check("ensemble keeps the level within 2 dB", abs(lvl) < 2.0)

print("\n== envelopes (mix 0) ==")
def envelope(script):
    probe(script); d = read_stereo('/tmp/env.raw')[:, 0]; w = 441
    return np.array([np.sqrt(np.mean(d[i:i + w] ** 2)) for i in range(0, len(d) - w, w)]), w / FS
env, dt = envelope(BASE + CH + "set atk 100\non 60\nrun 88200\nwrite /tmp/env.raw\n")
final = env[-20:].mean(); t50 = np.argmax(env > 0.5 * final) * dt; T = 0.004 * 600 ** (100 / 127); texp = 0.707 * T
print(f"      attack knob 100 = {T:.3f} s linear; amplitude (level squared) reaches 50% at {texp:.3f} s -> measured {t50:.3f} s")
check("attack timing within 15 %", abs(t50 / texp - 1) < 0.15)
env, dt = envelope(BASE + CH + "set atk 0\nset rel 90\non 60\nskip 22050\nrun 4410\noff 60\nrun 88200\nwrite /tmp/env.raw\n")
i_off = 4410 // 441; tail = env[i_off:]; hold = env[:i_off].mean(); t50 = np.argmax(tail < 0.5 * hold) * dt
T = 0.02 * 300 ** (90 / 127); texp = (1 - 0.707) * T
print(f"      release knob 90 = {T:.3f} s; amplitude falls to 50% at {texp:.3f} s -> measured {t50:.3f} s; silent after {np.argmax(tail < 1) * dt:.2f} s")
check("release timing within 15 %", abs(t50 / texp - 1) < 0.15)
check("release reaches silence on time", np.argmax(tail < 1) * dt < T + 0.15)

print("\n== headroom and robustness ==")
def pk(script): probe(script + "write /tmp/h.raw\n"); d = read_stereo('/tmp/h.raw'); return abs(d).max() / 32767, d
chord6 = ''.join(f"on {n}\n" for n in (48, 55, 60, 64, 67, 72)); chord10 = ''.join(f"on {n}\n" for n in (36, 43, 48, 52, 55, 60, 64, 67, 72, 76))
for p in range(6):
    a, _ = pk(f"patch {p}\n{chord6}skip 88200\nrun 44100\n"); b, _ = pk(f"patch {p}\n{chord10}skip 88200\nrun 44100\n")
    print(f"      patch {p} peak: 6 notes {a:.2f}, 10 notes {b:.2f}")
    check(f"patch {p}: 6-note chord leaves headroom (peak 0.05 .. 0.7 FS)", 0.05 < a < 0.7)
    check(f"patch {p}: 10-note chord below 0.9 FS", b < 0.9)
worst = "patch 0\nset buzz 127\nset breath 127\nset sub 127\nset det 127\nset bw 0\nset tilt 127\nset vol 127\nset vib 127\nset atk 0\nset talk 127\nset trate 127\nset glide 0\n" + ''.join(f"on {n}\n" for n in range(24, 120, 4)) + "pedal 1\nskip 44100\nrun 44100\n"
a, d = pk(worst)
check("everything at maximum, 24 notes: finite and within 16 bit", np.isfinite(d).all() and a <= 1.0, f"peak {a:.2f} FS")
print(f"\nDSP TESTS: {'PASS' if not fails else 'FAIL'} ({fails} failures)"); sys.exit(1 if fails else 0)
