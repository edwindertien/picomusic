# Render the MS-20 demo with the REAL engine:  python3 render_demo.py out.wav     (run from the staged host_test dir, see tests/run_tests.sh)
import sys; sys.path.insert(0, '.')
import numpy as np, dsp_common as d, wave
FS = 44100
d.build()
BAR = int(FS * 4 * 60 / 104)                      # one bar at 104 BPM
parts = []
def go(script, n):
    d.probe(script + f"run {n}\nwrite /tmp/ms_part.raw\n"); parts.append(np.fromfile('/tmp/ms_part.raw', dtype=np.int16).astype(float) / 32768)
def seq(patch, pat, bars, extra=""):
    go(f"all\npanic\nskip 4000\npatch {patch}\nbpm 104\npat {pat}\n{extra}play\n", bars * BAR)
    d.probe("stop\n")
seq(0, 0, 4)                                       # Screamer on the groove
# a held note, the low-pass sweeping up through its screaming peak
sweep = "all\npanic\nskip 4000\npatch 0\nset lpk 118\nset hpf 20\nset e1l 64\non 36 100\n"
for i, v in enumerate(range(24, 112, 2)): sweep += f"set lpf {v}\nrun 2600\n"
sweep += "off 36\nrun 20000\nwrite /tmp/ms_part.raw\n"; d.probe(sweep); parts.append(np.fromfile('/tmp/ms_part.raw', dtype=np.int16).astype(float) / 32768)
seq(2, 1, 4)                                       # Wobble on the acid pattern
seq(1, 2, 4)                                       # Zap on the pulse pattern
seq(3, 3, 4)                                       # Ring lead on the octave pattern
x = np.concatenate(parts); x = x / max(1e-9, np.abs(x).max()) * 0.9
with wave.open(sys.argv[1] if len(sys.argv) > 1 else '/tmp/demo_ms20.wav', 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(FS); w.writeframes((x * 32767).astype(np.int16).tobytes())
print("%.1f s" % (len(x) / FS))
