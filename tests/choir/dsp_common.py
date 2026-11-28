import subprocess, os, numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); FS = 44100
def build():
    r = subprocess.run(['bash', os.path.join(HERE, 'stage.sh'), os.path.join(HERE, '..', 'src')], capture_output=True, text=True); assert r.returncode == 0, r.stderr
    r = subprocess.run(['g++', '-std=gnu++17', '-O2', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-parameter', '-fsanitize=address,undefined,float-cast-overflow', '-fno-sanitize-recover=float-cast-overflow',
                        '-I', os.path.join(HERE, 'mock'), '-I', os.path.join(HERE, 'stage'), os.path.join(HERE, 'probe.cpp'), os.path.join(HERE, 'stage/wavetable.cpp'),
                        os.path.join(HERE, 'mock/mock_globals.cpp'), os.path.join(HERE, 'mock/mock_globals2.cpp'), '-o', os.path.join(HERE, 'build_probe')], capture_output=True, text=True)
    if r.returncode or 'warning' in r.stderr: print(r.stderr[:2000])
    assert r.returncode == 0
def probe(script):
    r = subprocess.run([os.path.join(HERE, 'build_probe')], input=script, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-1500:]
    return r.stdout
def read_stereo(path): return np.fromfile(path, dtype=np.int16).reshape(-1, 2).astype(float)
def sustained_rms(setup, note, skip=44100, run=22050, tmp='/tmp/p.raw', ch=0):
    probe(setup + f"on {note}\nskip {skip}\nrun {run}\nwrite {tmp}\n")
    d = read_stereo(tmp); return float(np.sqrt(np.mean(d[:, ch] ** 2)))

# ---- the vowel table, read from the firmware header (so the test and the firmware cannot disagree) ----
import re
def load_table():
    t = open(os.path.join(HERE, '..', 'src', 'choir_params.h')).read()
    body = t[t.index('FORMANT_TAB[N_VOICE_TYPES]'):t.index('// Loudness trim')]
    triples = re.findall(r'\{\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*\}', body)
    a = np.array(triples, dtype=float); assert a.shape == (4 * 5 * 5, 3), a.shape
    return a.reshape(4, 5, 5, 3)                      # [voice type][vowel][formant] = hz, dB, bw
def load_trims():
    t = open(os.path.join(HERE, '..', 'src', 'choir_params.h')).read()
    body = t[t.index('VOWEL_TRIM[N_VOICE_TYPES]'):]; body = body[:body.index('};')]
    v = [float(x) for x in re.findall(r'(\d+\.\d+)f', body)]; assert len(v) == 20; return np.array(v).reshape(4, 5)
def expected_bank(tab, trims, voice_knob, vowel_knob, size=1.0, bwscale=1.0):
    """formant frequencies, linear levels, bandwidths the engine should use (bilinear in vowel and voice type)"""
    tp, vp = voice_knob * 3 / 127, vowel_knob * 4 / 127; j, i = min(int(tp), 2), min(int(vp), 3); ft, fv = tp - j, vp - i
    lin = 10 ** (tab[:, :, :, 1] / 20) * trims[:, :, None]
    def bil(a): return (a[j, i] + fv * (a[j, i + 1] - a[j, i])) * (1 - ft) + (a[j + 1, i] + fv * (a[j + 1, i + 1] - a[j + 1, i])) * ft
    return bil(tab[:, :, :, 0]) * size, bil(lin), bil(tab[:, :, :, 2]) * bwscale
def bank_response(freqs, levels, bws, f):
    """complex response of the parallel TPT band-pass bank (bilinear transform with exact tan pre-warping) at frequencies f"""
    z = np.exp(2j * np.pi * f / FS); H = 0
    for fk, wk, bk in zip(freqs, levels, bws):
        g = np.tan(np.pi * min(fk, 6800.0) / FS); k = bk / fk; s = (1 / g) * (z - 1) / (z + 1)
        H = H + wk * k * s / (s * s + k * s + 1)
    return H
