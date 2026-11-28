"""Prints VOWEL_TRIM[voice type][vowel] that equalize the loudness of all 20 vowel / voice-type combinations (run after changing the vowel table).
The engine's output is linear in these numbers, so one pass is exact: new trim = old trim x (target / measured)."""
import sys, os, numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dsp_common import *
build(); TRIM = load_trims()
BASE = "patch 0\nset talk 0\nset emix 0\nset atk 0\nset det 0\nset vib 0\nset sub 0\nset breath 0\nset buzz 127\nset vol 127\n"
RANGE = {0: (36, 43, 48, 55), 1: (48, 55, 60, 67), 2: (55, 62, 67, 72), 3: (60, 67, 74, 81)}
r = np.zeros((4, 5))
for vt, vk in enumerate((0, 42.333, 84.667, 127)):
    for w in range(5):
        acc = [sustained_rms(BASE + f"set voice {int(round(vk))}\nset vowel {int(round(w * 127 / 4))}\n", n, skip=8000, run=22050) ** 2 for n in RANGE[vt]]
        r[vt, w] = np.sqrt(np.mean(acc))
tgt = np.sqrt(np.mean(r ** 2)); new = TRIM * tgt / r
print("measured rms:\n", np.round(r)); print(f"target {tgt:.0f}\nVOWEL_TRIM:")
for row in new: print("    { " + ", ".join(f"{v:.3f}f" for v in row) + " },")
