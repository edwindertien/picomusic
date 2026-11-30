# DSP tests of the MS-20 style voice against the REAL engine (ASan + UBSan build).
import sys; sys.path.insert(0, '.')
import numpy as np, dsp_common as d
FS = 44100
ok = True
def check(name, cond, detail=""):
    global ok; ok &= bool(cond); print(("PASS " if cond else "FAIL ") + name + (("  " + detail) if detail else ""))
# a clean test voice: VCO1 saw only, both filters wide open and undamped-free (Butterworth), no modulation, full sustain
CLEAN = dict(wav1=10, pw=64, oct1=40, wav2=0, oct2=40, pit2=64, mix1=127, mix2=0, noise=0, mgr=60, mgw=0, mpit=0, mpw=0, mfil=0, port=0,
             hpf=0, hpk=0, lpf=127, lpk=0, key=0, e1l=64, e1h=64, e1d=0, e1a=0, e1r=40, e2a=0, e2d=127, e2s=127, e2r=40, vol=70, e1p=64, gate=64)
def script(**kw):
    c = dict(CLEAN); c.update(kw); return "".join(f"set {k} {v}\n" for k, v in c.items())
BASE = script()
def audio(s, n=FS):
    d.probe(s + f"run {n}\nwrite /tmp/b.raw\n"); return np.fromfile('/tmp/b.raw', dtype=np.int16).astype(float) / 32768
def f0(x, lo, hi, n=1 << 19):
    s = np.log(np.abs(np.fft.rfft(x * np.hanning(len(x)), n)) + 1e-12); f = np.fft.rfftfreq(n, 1 / FS); m = np.where((f > lo) & (f < hi))[0]; i = m[np.argmax(s[m])]
    a, b, c = s[i - 1], s[i], s[i + 1]; return (i + 0.5 * (a - c) / (a - 2 * b + c)) * FS / n
def hz(note): return 440 * 2 ** ((note - 69) / 12)
def cents(a, b): return 1200 * np.log2(a / b)
def harm(x, f, k):                                   # amplitude of the sinusoid at EXACTLY k*f (windowed DTFT: no scalloping loss)
    n = np.arange(len(x)); w = np.hanning(len(x)); return abs(np.sum(w * x * np.exp(-2j * np.pi * k * f * n / FS))) * 2 / np.sum(w)
def blockenv(x, b=128): n = len(x) // b; return np.abs(x[:n * b]).reshape(n, b).max(1)
def db(v): return 20 * np.log10(v + 1e-12)
d.build()

# ---- oscillators: pitch ----
worst = 0
for note in (28, 36, 48, 60, 72, 84):
    x = audio(BASE + f"on {note} 100\n", 2 * FS)[FS // 2:]; worst = max(worst, abs(cents(f0(x, hz(note) * .8, hz(note) * 1.2), hz(note))))
check("VCO1 pitch within 1 cent, E1 .. C6", worst < 1.0, f"worst {worst:.2f} cents")
x = audio(BASE + "on 36 100\nbend 8191\n", 2 * FS)[FS:]; e = cents(f0(x, 70, 90), hz(38)); check("pitch bend +full = +2 semitones", abs(e) < 2, f"{e:+.2f} cents from D2")
a = f0(audio(BASE + "on 36 100\n", 2 * FS)[FS:], 50, 80); b = f0(audio(BASE + "set oct1 72\non 36 100\n", 2 * FS)[FS:], 100, 160)
check("OCT1: +1 octave", abs(cents(b, a) - 1200) < 2, f"{cents(b,a)-1200:+.2f} cents")
V2 = script(mix1=0, mix2=127)
a = f0(audio(V2 + "on 36 100\n", 2 * FS)[FS:], 50, 90); check("VCO2 at PIT2 = 64 is in unison with VCO1's pitch", abs(cents(a, hz(36))) < 1, f"{cents(a,hz(36)):+.2f} cents")
a = f0(audio(V2 + "set pit2 127\non 36 100\n", 2 * FS)[FS:], 100, 160); check("PIT2 127 = +11.81 semitones (the knob is +-12 st around 64)", abs(cents(a, hz(36)) - 1181.25) < 2, f"{cents(a,hz(36)):+.1f} cents")
a = f0(audio(V2 + "set oct2 72\non 36 100\n", 2 * FS)[FS:], 100, 160); check("OCT2: +1 octave", abs(cents(a, hz(36)) - 1200) < 2, f"{cents(a,hz(36))-1200:+.2f} cents")

# ---- oscillators: waveforms (raw, measured exactly) ----
def rawharm(wav, note, ks):
    d.probe(f"rawosc {wav} {note} 0 {2*FS} /tmp/o.f32\n"); x = np.fromfile('/tmp/o.f32', dtype=np.float32)[FS:].astype(float); a = [harm(x, hz(note), k) for k in ks]; return [db(v / a[0]) for v in a]
r = rawharm(0, 36, (1, 2, 3)); check("raw saw: harmonics 2, 3 at -6.0 / -9.5 dB (1/n), +-0.3 dB", abs(r[1] + 6.02) < .3 and abs(r[2] + 9.54) < .3, f"{r[1]:.2f} / {r[2]:.2f} dB")
r = rawharm(1, 36, (1, 2, 3, 5)); check("raw square: even harmonics absent (< -60 dB), 3rd -9.5, 5th -14.0 dB", r[1] < -60 and abs(r[2] + 9.54) < .3 and abs(r[3] + 13.98) < .3, f"{r[1]:.0f} / {r[2]:.2f} / {r[3]:.2f} dB")
r = rawharm(2, 36, (1, 2, 3, 5)); check("raw triangle: even harmonics absent, 3rd -19.1, 5th -28.0 dB (1/n^2)", r[1] < -60 and abs(r[2] + 19.08) < .3 and abs(r[3] + 27.96) < .3, f"{r[1]:.0f} / {r[2]:.2f} / {r[3]:.2f} dB")
r = rawharm(3, 36, (1, 2, 3, 4)); check("raw 25 % pulse: 2nd -3.0 dB, 3rd -9.5 dB, 4th absent (|sin(n pi d)| / n)", abs(r[1] + 3.01) < .3 and abs(r[2] + 9.54) < .3 and r[3] < -60, f"{r[1]:.2f} / {r[2]:.2f} / {r[3]:.0f} dB")
def alias_raw(note, wav, naive):
    d.probe(f"rawosc {wav} {note} {naive} {2*FS} /tmp/o.f32\n"); x = np.fromfile('/tmp/o.f32', dtype=np.float32)[FS:].astype(float); fr0 = hz(note); n = len(x)
    s = np.abs(np.fft.rfft(x * np.hanning(n))) ** 2; fr = np.fft.rfftfreq(n, 1 / FS); k = np.round(fr / fr0); hm = (np.abs(fr - k * fr0) < fr0 * 0.04 + 3 * FS / n) & (k >= 1)
    return 10 * np.log10(s[~hm & (fr > 50)].sum() / s[hm].sum())
for wav, nm in ((0, "saw"), (1, "square"), (3, "25 % pulse")):
    nb, pb = alias_raw(72, wav, 1), alias_raw(72, wav, 0); check(f"PolyBLEP {nm} beats a naive one by >= 15 dB at C5", nb - pb > 15, f"naive {nb:.1f} dB, PolyBLEP {pb:.1f} dB ({nb-pb:.0f} dB better)")
def alias_voice(note, wav, extra=""):
    x = audio(BASE + f"set wav1 {wav}\n{extra}on {note} 100\n", 2 * FS)[FS:]; fr0 = hz(note); n = len(x); s = np.abs(np.fft.rfft(x * np.hanning(n))) ** 2; fr = np.fft.rfftfreq(n, 1 / FS)
    k = np.round(fr / fr0); hm = (np.abs(fr - k * fr0) < fr0 * 0.04 + 3 * FS / n) & (k >= 1); return 10 * np.log10(s[~hm & (fr > 100)].sum() / s[hm].sum())
check("through the voice: non-harmonic energy < -38 dB at C2..C3 (saw)", max(alias_voice(36, 10), alias_voice(48, 10)) < -38, f"C2 {alias_voice(36,10):.1f}, C3 {alias_voice(48,10):.1f} dB")
check("... pulse wave (PW 25 %) too", alias_voice(48, 120, "set pw 32\n") < -38, f"{alias_voice(48,120,'set pw 32\n'):.1f} dB")

# ---- the pulse width knob and the ring modulator ----
for pwv in (28, 64, 100):
    dpw = 0.5 + 0.9 * (pwv - 64) / 127; x = audio(BASE + f"set wav1 120\nset pw {pwv}\non 36 100\n", 2 * FS)[FS:]; hh = [harm(x, hz(36), k) for k in (1, 2, 3, 4)]
    ex = [abs(np.sin(n * np.pi * dpw)) / n for n in (1, 2, 3, 4)]; err = max(abs(db(hh[i] / hh[0]) - db(ex[i] / ex[0])) for i in (1, 2) if ex[i] > 0.02)
    check(f"PW {pwv} (duty {dpw*100:.1f} %): harmonics 2 and 3 follow |sin(n pi d)| / n within 1 dB", err < 1.0, f"{err:.2f} dB")
x = audio(BASE + "set wav1 120\nset pw 64\non 36 100\n", 2 * FS)[FS:]; h = lambda k: harm(x, hz(36), k)
check("PW 64 is exactly a square wave: the 2nd harmonic is > 50 dB below the 3rd", db(h(2) / h(3)) < -50, f"{db(h(2)/h(3)):.1f} dB")
def sepdist(pv):
    r = 2 ** (((pv - 64) * 12 / 64) / 12); best = 9
    for n in range(0, 12):
        for m in range(0, 12):
            if (n + m) % 2 == 0: continue
            for s in (1, -1):
                fq = abs(n + s * m * r)
                for tgt in (1.0, r):
                    if (n, m) not in ((1, 0), (0, 1)): best = min(best, abs(fq - tgt))
    return best
PV = max(range(70, 120), key=sepdist); RING = script(mix1=0, mix2=127, wav2=110, pit2=PV)
x = audio(RING + "on 36 100\n", 2 * FS)[FS:]; r = 2 ** (((PV - 64) * 12 / 64) / 12); f1 = hz(36)
dif, sm, a1, a2 = harm(x, f1 * (r - 1), 1), harm(x, f1 * (r + 1), 1), harm(x, f1, 1), harm(x, f1 * r, 1)
check("ring modulator: sum and difference tones present, the two inputs absent (> 35 dB below)", db(max(a1, a2) / min(dif, sm)) < -35, f"diff {db(dif):.0f}, sum {db(sm):.0f}, VCO1 {db(a1):.0f}, VCO2 {db(a2):.0f} dB")

# ---- the filters: response against the analytic 12 dB/oct state-variable prototype ----
def sweep(kind, fc, k, f_lo, f_hi, n=24):
    out = d.probe(f"svfsweep {kind} {fc} {k} {f_lo} {f_hi} {n}\n"); fr = np.geomspace(f_lo, f_hi, n); return fr, np.array([float(v) for v in out.split()])
def analytic(kind, fc, k, fr):
    g = np.tan(np.pi * fc / FS); w = np.tan(np.pi * fr / FS) / g; den = np.abs((1 - w ** 2) + 1j * k * w); return db((w ** 2 if kind == "hp" else 1) / den)
worst = 0
for kind in ("lp", "hp"):
    for fc, k in ((300, 1.4142), (2000, 1.4142), (1000, 0.7), (4000, 0.4)):
        fr, m = sweep(kind, fc, k, fc / 8, min(fc * 4, 18000)); worst = max(worst, np.abs(m - analytic(kind, fc, k, fr)).max())
check("LP and HP responses match the analytic 12 dB/oct prototype (fc 300 Hz .. 4 kHz, k 1.41 .. 0.4) within 0.3 dB", worst < 0.3, f"worst {worst:.3f} dB")
fr, m = sweep("lp", 200, 1.4142, 800, 1600, 2); check("LP slope two octaves above the cutoff: 12 dB per octave (11.5 .. 12.5)", 11.5 < -(m[1] - m[0]) < 12.5, f"{-(m[1]-m[0]):.2f} dB per octave")
fr, m = sweep("lp", 1000, 1.4142, 999, 1001, 2); check("Butterworth setting (PEAK 0): -3 dB at the cutoff", abs(m[0] + 3.01) < 0.2, f"{m[0]:.2f} dB")
fr, m = sweep("hp", 1000, 1.4142, 125, 250, 2); check("HP slope below the cutoff: ~12 dB per octave", 11 < (m[1] - m[0]) < 13.5, f"{m[1]-m[0]:.1f} dB per octave")
for kind in ("lp", "hp"):
    fr, m = sweep(kind, 1000, 0.1, 900, 1100, 41); check(f"{kind.upper()} peak at k = 0.1: about +20 dB at the cutoff (1/k)", abs(m.max() - 20) < 1.5, f"{m.max():.1f} dB")

# ---- the filter knobs: cutoff mapping, peak, tracking ----
def peak_hz(s, lo, hi, n=3 * FS):
    x = audio(s, n)[FS:]; return f0(x, lo, hi)
def selfosc(kind, cut, note=36, extra=""):
    pk = "lpk" if kind == "lp" else "hpk"; other = {"lp": "set hpf 0\n", "hp": "set lpf 127\n"}[kind]
    return audio(script(mix1=0, vol=110, **{pk: 127, "lpf" if kind == "lp" else "hpf": cut}) + extra + f"on {note} 100\n", 4 * FS)[2 * FS:]
rows = []; worst = 0
for kind in ("lp", "hp"):
    for cut in (40, 60, 80, 100):
        target = 20 * 2 ** (cut * 9.6 / 127); x = selfosc(kind, cut); e = cents(f0(x, target * .6, target * 1.4), target); worst = max(worst, abs(e)); rows.append((kind, round(target), round(e)))
check("PEAK 127 self-oscillates close to the CUTOFF (within 40 cents, 160 Hz .. 4 kHz) in both filters", worst < 40, str(rows))
x = selfosc("lp", 80); check("self-oscillation is a healthy bounded tone (peak 0.05 .. 0.99)", 0.05 < np.abs(x).max() < 0.99, f"peak {np.abs(x).max():.2f}")
xn = audio(script(mix1=0, vol=110, lpk=110, lpf=80) + "on 36 100\n", 4 * FS)[2 * FS:]; check("PEAK 110 does NOT self-oscillate (silence in, silence out)", np.abs(xn).max() < 0.002, f"peak {np.abs(xn).max():.5f}")
p = [f0(selfosc("lp", 60, n, "set key 127\n"), 20, 4000) for n in (36, 48, 60)]
check("KEY 127: the cutoff follows the keyboard, 1 octave per octave (+-30 cents)", abs(cents(p[1], p[0]) - 1200) < 30 and abs(cents(p[2], p[1]) - 1200) < 30, f"{p[0]:.1f} {p[1]:.1f} {p[2]:.1f} Hz")
p = [f0(selfosc("lp", 60, n), 20, 4000) for n in (36, 60)]; check("KEY 0: the cutoff stays put", abs(cents(p[1], p[0])) < 5, f"{p[0]:.1f} / {p[1]:.1f} Hz")
p = [f0(selfosc("lp", 60, n, "set key 64\n"), 20, 4000) for n in (36, 60)]; check("KEY 64: half tracking", abs(cents(p[1], p[0]) - 2400 * 64 / 127) < 25, f"{cents(p[1],p[0]):.0f} cents for 24 semitones (expected {2400*64/127:.0f})")
HI = script(mix1=127, mix2=127, wav2=0, noise=127, lpk=127, lpf=80, vol=110)
a = audio(script(mix1=127, lpk=127, lpf=80, vol=110) + "on 36 100\n", 3 * FS)[FS:]; b = audio(HI + "on 36 100\n", 3 * FS)[FS:]
check("a screaming filter stays bounded however hard it is driven (3 sources at full level: peak < 1, within 9 dB of one source)", np.abs(b).max() < 1.0 and db(np.abs(b).max() / np.abs(a).max()) < 9, f"peak {np.abs(a).max():.2f} -> {np.abs(b).max():.2f}")
def thd(x, f):
    h = [harm(x, f, k) for k in range(1, 8)]; return db(np.sqrt(sum(v * v for v in h[1:])) / h[0])
lo = audio(script(mix1=0, mix2=0, noise=0, lpk=127, lpf=80, vol=110) + "on 36 100\n", 3 * FS)[FS:]
check("the self-oscillation is a slightly distorted sine (THD between -40 and -15 dB)", -40 < thd(lo, f0(lo, 100, 4000)) < -15, f"THD {thd(lo, f0(lo,100,4000)):.1f} dB")

# ---- MG ----
def mgrun(extra, n=3000):
    d.probe(script(**extra) + f"on 36 100\nmgrun {n} /tmp/mg.f32\n"); return np.fromfile('/tmp/mg.f32', dtype=np.float32).astype(float)
for v in (30, 70, 100):
    f = 0.1 * 600 ** (v / 127); n = int(max(3 * FS / 16 / f, 400)); y = mgrun(dict(mgr=v, mgw=0), n); sgn = np.where(y[:-1] < 0, 1, 0) * np.where(y[1:] >= 0, 1, 0); est = sgn.sum() / (n * 16 / FS)
    check(f"MG rate {v}: {f:.2f} Hz (triangle zero-crossings, +-8 %)", abs(est - f) < 0.08 * f + 0.1, f"measured {est:.2f} Hz")
y = mgrun(dict(mgr=90, mgw=0)); check("MG triangle: -1 .. +1 and symmetric", abs(y.max() - 1) < 0.05 and abs(y.min() + 1) < 0.05 and abs(y.mean()) < 0.05, f"{y.min():.2f} .. {y.max():.2f}, mean {y.mean():.2f}")
y = mgrun(dict(mgr=90, mgw=40)); check("MG saw: falls from +1 to -1 then jumps back", y.max() > 0.95 and y.min() < -0.95 and np.diff(y).max() > 1.0, f"{y.min():.2f} .. {y.max():.2f}")
y = mgrun(dict(mgr=90, mgw=70)); check("MG square: only +-1", np.all(np.abs(np.abs(y) - 1) < 1e-6))
y = mgrun(dict(mgr=90, mgw=120), 6000); ch = np.abs(np.diff(y)) > 1e-9; f = 0.1 * 600 ** (90 / 127); n_ch = ch.sum(); exp = 6000 * 16 / FS * f
check("MG sample & hold: steps once per MG cycle, random values spread over +-1", abs(n_ch - exp) < 0.15 * exp + 1 and y.min() < -0.5 and y.max() > 0.5, f"{n_ch} steps, expected {exp:.0f}; {y.min():.2f} .. {y.max():.2f}")
# MG -> pitch: vibrato depth
x = audio(BASE + "set mgr 50\nset mpit 60\non 48 100\n", 4 * FS)[FS:]; fr = []
for i in range(0, len(x) - 4096, 1024): w = x[i:i + 4096]; fr.append(f0(w, 100, 140, 1 << 16))
spread = cents(max(fr), min(fr)); exp = 2 * 1200 * (12 * (60 / 127) ** 2) / 12 * 1.0
check("MG -> pitch: the vibrato swings +-depth (MPIT 60 = +-2.7 st, measured peak-to-peak within 25 %)", abs(spread - exp) < 0.25 * exp, f"{spread:.0f} cents peak-to-peak, expected {exp:.0f}")
x = audio(script(wav1=96, pw=64, mgr=50, mpw=127) + "on 48 100\n", 4 * FS)[FS:]; bal = [np.mean(x[i:i + 4096] > 0) for i in range(0, len(x) - 4096, 2048)]
check("MG -> pulse width: PWM (the duty cycle of the pulse wave sweeps widely)", max(bal) - min(bal) > 0.3, f"duty {min(bal):.2f} .. {max(bal):.2f} of the output is positive")
def bright(x): s = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2; fr = np.fft.rfftfreq(len(x), 1 / FS); return s[fr > 1500].sum() / s.sum()
x = audio(script(lpf=64, mgr=50, mfil=100) + "on 36 100\n", 4 * FS)[FS:]; br = np.array([bright(x[i:i + 4096]) for i in range(0, len(x) - 4096, 2048)])
check("MG -> LPF: the brightness moves with the MG (max/min > 5x)", br.max() / max(br.min(), 1e-9) > 5, f"{br.min():.5f} .. {br.max():.5f}")

# ---- EG1 ----
def eg1(extra, n=1500, release_at=None):
    s = script(**extra) + "on 36 100\n"
    if release_at is None: d.probe(s + f"eg1run {n} /tmp/e.f32\n")
    else: d.probe(s + f"skip {release_at * 16}\noff 36\neg1run {n} /tmp/e.f32\n")
    return np.fromfile('/tmp/e.f32', dtype=np.float32).astype(float)
T = 16 / FS
e = eg1(dict(e1d=70, e1a=60), 3000); dl = 0.005 * 400 ** (70 / 127); at = 0.001 * 2000 ** (60 / 127)
t_start = (np.argmax(e > 1e-6)) * T; t_top = (np.argmax(e >= 0.999)) * T
check("EG1 delay: nothing happens for the set delay", abs(t_start - dl) < 0.1 * dl + 0.004, f"starts at {t_start*1000:.0f} ms, expected {dl*1000:.0f} ms")
check("EG1 attack: rises linearly to 1 in the set time (+-10 %)", abs((t_top - t_start) - at) < 0.1 * at + 0.003, f"{(t_top-t_start)*1000:.0f} ms, expected {at*1000:.0f} ms")
check("EG1 holds at 1 while the key is down", e[np.argmax(e >= 0.999):].min() > 0.999)
e = eg1(dict(e1d=0, e1a=0, e1r=70), 4000, release_at=40); rt = 0.005 * 600 ** (70 / 127); idx = np.where(e > 0.01)[0]; m = (idx[-1] + 1) * T
check("EG1 release: -40 dB after the set time (+-25 %)", abs(m - rt) < 0.25 * rt, f"{m*1000:.0f} ms, expected {rt*1000:.0f} ms")
x = audio(BASE + "set e1p 127\nset e1a 0\non 36 100\n", 2 * FS)[FS:]; e = cents(f0(x, 150, 400), hz(36)); check("EG1 -> pitch: +23.6 st at full depth, held", abs(e - 2362.5) < 5, f"{e:.1f} cents (expected 2362.5)")
b0 = bright(audio(script(lpf=40, e1l=64, e1a=0) + "on 36 100\n", int(.2 * FS))); b1 = bright(audio(script(lpf=40, e1l=127, e1a=0) + "on 36 100\n", int(.2 * FS)))
check("EG1 -> LPF opens the filter (brightness up >= 5x)", b1 > 5 * b0, f"{b0:.5f} -> {b1:.5f}")
b2 = bright(audio(script(lpf=90, e1l=0, e1a=0) + "on 36 100\n", int(.2 * FS))); b3 = bright(audio(script(lpf=90, e1l=64, e1a=0) + "on 36 100\n", int(.2 * FS)))
check("EG1 -> LPF with a negative depth closes it", b2 < 0.3 * b3, f"{b3:.5f} -> {b2:.5f}")

# ---- EG2 (amplifier ADSR) ----
def rms_env(x, win): return np.sqrt(np.convolve(x ** 2, np.ones(win) / win, 'same'))
AT = BASE + "set e2d 127\n"
for v in (40, 70):
    T_ = 0.001 * 2000 ** (v / 127); x = audio(AT + f"set e2a {v}\non 72 100\n", int(3 * T_ * FS) + 4000); e = rms_env(x, 84); m = (np.argmax(e >= 0.5 * e[int(2 * T_ * FS):].max())) / FS
    check(f"EG2 attack {v}: 50 % point at T/2 (+-20 %)", abs(m - T_ / 2) < 0.2 * T_ / 2 + 0.001, f"measured {m*1000:.1f} ms, expected {T_/2*1000:.1f} ms")
for v in (50, 80):
    T_ = 0.005 * 600 ** (v / 127); e = blockenv(audio(BASE + f"set e2s 0\nset e2d {v}\non 60 100\n", int(1.6 * T_ * FS) + 4000)); pk = e.max(); idx = np.where(e > pk * 0.01)[0]; m = (idx[-1] + 1) * 128 / FS
    check(f"EG2 decay {v}: -40 dB after T (+-25 %)", abs(m - T_) < 0.25 * T_, f"measured {m*1000:.0f} ms, expected {T_*1000:.0f} ms")
for v in (40, 70):
    T_ = 0.005 * 600 ** (v / 127); x = audio(BASE + f"set e2r {v}\non 36 100\nrun 22050\noff 36\n", int(1.6 * T_ * FS) + 22050)[22050:]; e = blockenv(x); pk = e.max(); idx = np.where(e > pk * 0.01)[0]; m = (idx[-1] + 1) * 128 / FS
    check(f"EG2 release {v}: -40 dB after T (+-25 %)", abs(m - T_) < 0.25 * T_, f"measured {m*1000:.0f} ms, expected {T_*1000:.0f} ms")

# ---- portamento and legato ----
def pitches(s, steps, per=441):
    out = []
    for i in range(steps): r = d.probe(s + f"skip {per*(i+1)}\nstatus\n"); out.append(float(r.split("pitch=")[1].split()[0]))
    return np.array(out)
G = BASE + "set port 80\n"; T_ = 0.01 * 300 ** (80 / 127)
traj = pitches(G + "on 36 100\nskip 3000\non 48 100\n", 40, int(T_ * FS / 8)); tt = (np.arange(40) + 1) * (T_ / 8); tgt = 36 + 12 * (1 - 0.01 ** (tt / T_))
check("portamento: overlapping notes glide exponentially (99 % in the set time)", np.abs(traj - tgt).max() < 0.25, f"max deviation {np.abs(traj-tgt).max():.2f} semitones, T = {T_*1000:.0f} ms")
j = pitches(G + "on 36 100\nskip 3000\noff 36\nskip 20\non 48 100\n", 1, 40)
check("portamento: a key pressed while the release is still sounding glides too (the MS-20 always glides)", 36 < j[0] < 47, f"{j[0]:.3f}")
j = pitches(G + "on 36 100\nskip 3000\noff 36\nskip 150000\non 48 100\n", 1, 40); check("portamento: a note after silence jumps straight to its pitch", abs(j[0] - 48) < 0.01, f"{j[0]:.3f}")
check("portamento 0 = off, even when notes overlap", abs(pitches(BASE + "on 36 100\nskip 3000\non 48 100\n", 1, 40)[0] - 48) < 0.01)
st = d.probe(G + "set e2a 100\non 36 100\nskip 60000\non 48 100\nskip 400\nstatus\n"); al = float(st.split("alevel=")[1].split()[0]); stage = int(st.split("astage=")[1].split()[0])
check("legato note does NOT retrigger the envelopes (stays in sustain at full level)", stage == 3 and al > 0.99, f"stage {stage}, level {al:.3f}")
st = d.probe(G + "set e2a 100\nset e2s 80\non 36 100\nskip 60000\noff 36\nskip 40\non 48 100\nskip 100\nstatus\n"); stage = int(st.split("astage=")[1].split()[0])
check("a detached note retriggers the envelopes (attack)", stage == 1, f"stage {stage}")

# ---- mono key priority, pedal ----
ev = [tuple(map(int, l.split()[2:4])) for l in d.probe("on 36 100\nskip 100\non 40 100\nskip 100\non 43 100\nskip 100\noff 43\nskip 100\noff 40\nskip 100\noff 36\nskip 100\ntrace\n").split('\n') if l.startswith('T ')]
check("mono: last note wins; key releases walk back down the stack", ev == [(1, 36), (2, 40), (2, 43), (2, 40), (2, 36), (0, 36)], str(ev))
ev = [tuple(map(int, l.split()[2:4])) for l in d.probe("pedal 1\non 36 100\nskip 100\noff 36\nskip 100\ntrace\n").split('\n') if l.startswith('T ')]
check("sustain pedal holds the note after the key is released", ev == [(1, 36)], str(ev))

# ---- patches: loudness of the same groove, headroom ----
import calibrate_patches as cp
lv = [cp.level(p, int(d.probe(f"patch {p}\nparam? 31\n").split()[1])) for p in range(4)]
check("the four patches play the same groove within 4 dB of each other", max(l[0] for l in lv) - min(l[0] for l in lv) < 4.0, " / ".join(f"{l[0]:.1f}" for l in lv) + " dBFS RMS")
check("no patch clips the groove (peak < 0.95)", all(l[1] < 0.95 for l in lv), " / ".join(f"{l[1]:.2f}" for l in lv))
check("no patch is silent (RMS > -45 dBFS)", all(l[0] > -45 for l in lv), " / ".join(f"{l[0]:.1f}" for l in lv))

# ---- stability, silence, determinism ----
EXT = "".join(f"set {k} 127\n" for k in ("mix1", "mix2", "noise", "hpk", "lpk", "lpf", "e1l", "e1h", "e1p", "vol", "key", "mpit", "mpw", "mfil", "mgr")) + "set e2s 127\nset wav2 110\nset mgw 120\n"
worst = 0; fin = True
for note in (24, 36, 60, 84, 96):
    x = audio(EXT + f"on {note} 127\n", FS); fin &= bool(np.isfinite(x).all()); worst = max(worst, np.abs(x).max())
check("every control at 127 (both peaks screaming, MG on S&H, ring mod): finite, below full scale", fin and worst < 1.0, f"peak {worst:.3f}")
x = audio("on 36 100\noff 36\n", 3 * FS)
check("a released note goes completely silent (exact zeros, voice idle)", np.abs(x[-FS:]).max() == 0 and "active=0" in d.probe("on 36 100\noff 36\nskip %d\nstatus\n" % (3 * FS)), "")
a = audio("patch 2\non 36 100\n", 20000); b = audio("patch 2\non 36 100\n", 20000); check("deterministic (identical runs are bit-identical)", np.array_equal(a, b))
print("\nALL DSP TESTS PASS" if ok else "\nDSP TESTS FAILED"); sys.exit(0 if ok else 1)
