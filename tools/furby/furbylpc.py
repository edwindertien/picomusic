#!/usr/bin/env python3
"""
furbylpc.py -- analysis half of the Furby slice instrument.

  WAV  ->  denoise (spectral gate)  ->  11.025 kHz  ->  LPC-12 frames (10 ms)  ->  gain fitted by analysis-by-synthesis

A frame is what the firmware's lattice filter needs:  gain, pitch, voicing, 12 reflection coefficients.
The reference synthesiser (synth()) is the same signal chain the firmware runs, so the gains fitted here
come out right on the Pico.  Everything is plain numpy/scipy.
"""
import wave
import numpy as np
from scipy.signal import stft, istft, resample_poly, lfilter, butter, sosfiltfilt, medfilt

SR = 11025                      # analysis / lattice rate
ORDER = 12
HOP = 110                       # samples per frame  -> 100.2 frames/s
WIN = int(SR * 0.025)
FPS = SR / HOP
PRE = 0.95                      # pre-emphasis used by the analysis, undone by the synthesis


def load_wav(path):
    w = wave.open(path)
    ch, sw, sr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
    raw = w.readframes(n)
    if sw == 2:   x = np.frombuffer(raw, dtype='<i2') / 32768.0
    elif sw == 1: x = (np.frombuffer(raw, dtype=np.uint8) - 128) / 128.0
    elif sw == 3:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        x = ((b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)) << 8 >> 8) / 8388608.0
    else: raise ValueError("unsupported sample width %d" % sw)
    if ch > 1: x = x.reshape(-1, ch).mean(1)
    return x, sr


def write_wav(path, x, sr=SR, peak=0.9):
    x = x / (np.abs(x).max() + 1e-9) * peak
    w = wave.open(path, 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr)
    w.writeframes((x * 32767).astype('<i2').tobytes()); w.close()


def denoise(x, sr, floor_db=-12):
    """Spectral gate: noise profile = quietest 10 % of the STFT frames, Wiener-like gain, floor -12 dB."""
    f, t, Z = stft(x, sr, nperseg=1024, noverlap=768)
    P = np.abs(Z) ** 2; e = P.sum(0); q = e <= np.quantile(e, 0.10)
    N = P[:, q].mean(1, keepdims=True)
    snr = np.maximum(P / N - 1, 0); g = np.maximum(snr / (snr + 1), 10 ** (floor_db / 20))
    g = np.apply_along_axis(lambda r: np.convolve(r, [.25, .5, .25], 'same'), 1, g)
    _, y = istft(Z * g, sr, nperseg=1024, noverlap=768)
    return y[:len(x)]


def prepare(path):
    """WAV file -> cleaned mono signal at SR"""
    x, sr = load_wav(path)
    if sr != SR:
        from math import gcd
        g = gcd(int(sr), SR); x = resample_poly(x, SR // g, int(sr) // g)
    return denoise(x, SR)


def levinson(r, p):
    a = np.zeros(p + 1); a[0] = 1; e = r[0] + 1e-9; k = np.zeros(p)
    for i in range(1, p + 1):
        acc = r[i] + np.dot(a[1:i], r[i - 1:0:-1]); ki = -acc / e; k[i - 1] = ki
        a[1:i + 1] = a[1:i + 1] + ki * np.r_[a[i - 1:0:-1], 1]
        e *= 1 - ki * ki
        if e <= 0: break
    return a, k, e


def pitch_track(x, fmin=80, fmax=450):
    """Normalised autocorrelation candidates (< 1.6 kHz), Viterbi smoothing, unvoiced gaps bridged."""
    sos = butter(4, 1600, 'low', fs=SR, output='sos'); xl = sosfiltfilt(sos, x)
    W = int(SR * 0.040); n = (len(x) - WIN) // HOP; lo, hi = int(SR / fmax), int(SR / fmin); win = np.hanning(W)
    C = []
    for i in range(n):
        c = i * HOP + WIN // 2; s = xl[max(0, c - W // 2):c + W // 2]
        if len(s) < W: s = np.pad(s, (0, W - len(s)))
        s = (s - s.mean()) * win; r = np.correlate(s, s, 'full')[W - 1:]
        nac = r[:hi + 2] / (r[0] + 1e-9)
        pk = [l for l in range(lo, hi) if nac[l] > nac[l - 1] and nac[l] >= nac[l + 1]]
        pk = sorted(pk, key=lambda l: -nac[l])[:4] or [lo + int(np.argmax(nac[lo:hi]))]
        C.append([(SR / l, nac[l]) for l in pk])
    cost = [np.array([-v for _, v in C[0]])]; bp = []
    for i in range(1, n):
        cur, b = [], []
        for f, v in C[i]:
            t = [cost[-1][j] + 0.6 * abs(np.log2(f / C[i - 1][j][0])) for j in range(len(C[i - 1]))]
            j = int(np.argmin(t)); cur.append(t[j] - v); b.append(j)
        cost.append(np.array(cur)); bp.append(b)
    j = int(np.argmin(cost[-1])); path = [j]
    for b in reversed(bp): j = b[j]; path.append(j)
    path = path[::-1]
    f0 = np.array([C[i][path[i]][0] for i in range(n)]); v = np.array([C[i][path[i]][1] for i in range(n)])
    lf = np.log2(f0); ok = v >= 0.3
    if ok.sum() > 3: lf = np.interp(np.arange(len(lf)), np.where(ok)[0], lf[ok])
    lf = medfilt(lf, 5); lf = np.convolve(np.pad(lf, 2, 'edge'), np.ones(5) / 5, 'valid')
    return 2 ** lf, v


def analyse(x):
    """-> list of frames [gain, f0, voicing 0..1, k[12]]"""
    pre = lfilter([1, -PRE], 1, x); n = (len(x) - WIN) // HOP; win = np.hanning(WIN); W2 = (win ** 2).sum(); F = []
    f0, v = pitch_track(x)
    lag = np.exp(-0.5 * (2 * np.pi * 60 / SR * np.arange(ORDER + 1)) ** 2)     # lag window: no razor-sharp poles
    for i in range(n):
        s = pre[i * HOP:i * HOP + WIN] * win
        r = np.correlate(s, s, 'full')[WIN - 1:WIN + ORDER]; r[0] *= 1.0001
        a, k, e = levinson(r * lag, ORDER)
        F.append([np.sqrt(max(e, 0) / W2), f0[i], float(np.clip((v[i] - 0.25) / 0.30, 0, 1)), k])
    return F


def synth(F, fixed=None, jitter=0.01, seed=1):
    """Reference synthesiser = the firmware's signal chain (pulse train + noise -> lattice -> de-emphasis -> DC block)."""
    rng = np.random.default_rng(seed); n = len(F); N = n * HOP; t = np.arange(N) / HOP
    g = np.array([f[0] for f in F]); f0 = np.array([f[1] for f in F]); vv = np.array([f[2] for f in F]); K = np.array([f[3] for f in F])
    gi = np.interp(t, np.arange(n), g); vi = np.interp(t, np.arange(n), vv)
    fi = np.interp(t, np.arange(n), f0) if fixed is None else np.full(N, float(fixed))
    exv = np.zeros(N); ph = 0.
    for j in range(N):
        ph += fi[j] * (1 + jitter * rng.standard_normal()) / SR
        if ph >= 1: ph -= 1; exv[j] = np.sqrt(SR / fi[j])
    exv = lfilter([0.18, 0.64, 0.18], 1, exv) * np.sqrt(1 / 0.4552)
    nz = rng.standard_normal(N)
    ex = (vi * exv * 0.97 + vi * nz * 0.12 + (1 - vi) * nz) * gi
    p = K.shape[1]; b = np.zeros(p + 1); y = np.zeros(N)
    for j in range(N):
        fr = min(int(t[j]), n - 2); w = t[j] - fr; k = K[fr] * (1 - w) + K[fr + 1] * w
        f = ex[j]
        for i in range(p, 0, -1):
            f = f - k[i - 1] * b[i - 1]; b[i] = b[i - 1] + k[i - 1] * f
        b[0] = f; y[j] = f
    y = lfilter([1], [1, -PRE], y)
    return lfilter([1, -1], [1, -0.995], y)


def fit_gain(F, y, iters=2):
    """Analysis-by-synthesis: render, compare the level of every 10 ms frame with the cleaned original, correct the gains."""
    G = [f[0] for f in F]
    for _ in range(iters):
        for f, g in zip(F, G): f[0] = g
        s = synth(F); n = len(F)
        ro = np.array([np.sqrt((y[i * HOP:(i + 1) * HOP] ** 2).mean()) for i in range(n)])
        rs = np.array([np.sqrt((s[i * HOP:(i + 1) * HOP] ** 2).mean()) for i in range(n)])
        c = np.convolve(np.clip((ro + 1e-3) / (rs + 1e-3), 0.5, 2), np.ones(5) / 5, 'same')
        G = [g * ci for g, ci in zip(G, c)]
    for f, g in zip(F, G): f[0] = g
    return F


def trim_silence(F, floor_db=-45, keep=2):
    """cut leading / trailing frames whose gain is below floor_db relative to the loudest frame (less key latency)"""
    g = np.array([f[0] for f in F]); thr = g.max() * 10 ** (floor_db / 20)
    idx = np.where(g > thr)[0]
    if len(idx) == 0: return F
    return F[max(0, idx[0] - keep): idx[-1] + 1 + keep]


def level_of(y, win_ms=50):
    """loudest short-time RMS of a rendered unit"""
    w = int(SR * win_ms / 1000)
    return max(np.sqrt(np.mean(y[i:i + w] ** 2)) for i in range(0, max(1, len(y) - w + 1), w // 2))


def normalise(F, rendered, target_rms=0.2):
    """scale the gains so the loudest 50 ms of every unit renders at the same level (balanced keyboard)"""
    s = target_rms / (level_of(rendered) + 1e-9)
    for f in F: f[0] *= s
    return F
