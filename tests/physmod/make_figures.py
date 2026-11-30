"""Draws the figures of the PhysMod README chapter from the data printed by figures.cpp (real engine) and the demo WAV.
   usage: make_figures.py <figures.txt> <note dir> <demo.wav> <out dir>"""
import sys, wave, numpy as np
import matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
fig_txt, notedir, demo, out = sys.argv[1:5]
BG, PAN, FG, MUT, GRID = '#10141c', '#171c27', '#e4e7ee', '#98a1b3', '#262d3b'
C = ['#7aa2f7', '#6ee7c8', '#ffb454', '#f7768e']
def style(ax, title=None):
    ax.set_facecolor(PAN); ax.grid(True, color=GRID, lw=.5); ax.tick_params(colors=MUT)
    for s in ax.spines.values(): s.set_color(GRID)
    if title: ax.set_title(title, color=FG, fontsize=10)
    ax.xaxis.label.set_color(MUT); ax.yaxis.label.set_color(MUT)
def leg(ax): ax.legend(facecolor=PAN, edgecolor=GRID, labelcolor=FG, fontsize=8)
rows = [l.split() for l in open(fig_txt)]
def sel(k): return [r[1:] for r in rows if r[0] == k]

# 1 stiffness
f, ax = plt.subplots(1, 2, figsize=(11, 3.8), facecolor=BG)
for inha, c in zip((0, 64, 127), C):
    d = np.array([[float(v) for v in r] for r in sel('stiff') if int(r[0]) == inha])
    d = d[np.abs(1200*np.log2(d[:, 4]/d[:, 3])) < 15]          # drop the partials whose peak the search could not find (a node, or too weak)
    k, harm, pred, got = d[:, 1], d[:, 2], d[:, 3], d[:, 4]
    ax[0].plot(k, 1200*np.log2(pred/harm), '-', color=c, lw=1, alpha=.6)
    ax[0].plot(k, 1200*np.log2(got/harm), 'o', color=c, ms=4, label=f'INHA {inha}')
style(ax[0], 'A2: partials of a stiff string, in cents above the harmonic series'); ax[0].set_xlabel('partial number'); ax[0].set_ylabel('cents'); leg(ax[0])
ax[0].text(0.03, .92, 'line: k·f0·√(1+B·k²), dots: measured on the engine', transform=ax[0].transAxes, color=MUT, fontsize=8)
rd = [r for r in sel('decay')]; keys = np.array([float(r[0]) for r in rd]); des = np.array([float(r[1]) for r in rd]); m1 = np.array([float(r[2]) for r in rd]); m6 = np.array([float(r[3]) for r in rd])
ax[1].semilogy(keys, des, '-', color=C[0], lw=1, alpha=.7, label='designed T60 (fundamental)'); ax[1].semilogy(keys, m1, 'o', color=C[0], ms=4, label='measured, fundamental')
ok = (keys <= 66) & (m6 > 0); ax[1].semilogy(keys[ok], m6[ok], 's', color=C[2], ms=4, label='measured, 6th partial')
style(ax[1], 'decay time T60 against key (Grand, DECAY 70)'); ax[1].set_xlabel('MIDI key'); ax[1].set_ylabel('s'); leg(ax[1])
f.tight_layout(); f.savefig(f'{out}/strings.png', dpi=120, facecolor=BG); plt.close(f)

# 2 hammer + bark
f, ax = plt.subplots(1, 2, figsize=(11, 3.8), facecolor=BG)
for hard, c in zip((20, 64, 110), C):
    d = np.array([[float(v) for v in r] for r in sel('hammer') if int(r[0]) == hard]); ax[0].plot(d[:, 1], d[:, 2], '-o', color=c, ms=3, label=f'HARD {hard}')
style(ax[0], 'piano G3: brightness against velocity'); ax[0].set_xlabel('velocity'); ax[0].set_ylabel('spectral centroid (harmonics)'); leg(ax[0])
for bark, c in zip((0, 52, 127), C):
    d = np.array([[float(v) for v in r] for r in sel('bark') if int(r[0]) == bark]); ax[1].plot(d[:, 1], 20*np.log10(d[:, 2]+1e-6), '-o', color=c, ms=3, label=f'BARK {bark}')
style(ax[1], 'Wurlitzer E3: 2nd harmonic against velocity'); ax[1].set_xlabel('velocity'); ax[1].set_ylabel('2nd / 1st harmonic (dB)'); ax[1].set_ylim(-70, 0); leg(ax[1])
f.tight_layout(); f.savefig(f'{out}/hammer_bark.png', dpi=120, facecolor=BG); plt.close(f)

# 3 spectra of the four models
names = ['Grand', 'Wurly 200A', 'Rhodes Mk I', 'Clav D6']
f, ax = plt.subplots(1, 4, figsize=(12, 3.4), facecolor=BG, sharey=True)
fs = 44100
for md in range(4):
    for vel, c in ((20, C[0]), (110, C[2])):
        x = np.fromfile(f'{notedir}/note_{md}_{vel}.f32', dtype=np.float32)[600:600+8192]; w = np.hanning(len(x))
        s = 20*np.log10(np.abs(np.fft.rfft(x*w))/len(x)*4+1e-9); s -= s.max(); fr = np.fft.rfftfreq(len(x), 1/fs)      # each spectrum relative to its own strongest partial
        ax[md].plot(fr, s, color=c, lw=.6, label=f'velocity {vel}')
    style(ax[md], f'{names[md]}, C3'); ax[md].set_xlim(0, 6000); ax[md].set_ylim(-100, 3); ax[md].set_xlabel('Hz')
ax[0].set_ylabel('dB re the strongest partial'); leg(ax[0]); f.tight_layout(); f.savefig(f'{out}/spectra.png', dpi=120, facecolor=BG); plt.close(f)

# 4 demo spectrogram
w = wave.open(demo); x = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).reshape(-1, 2)[:, 0]/32768.
f, ax = plt.subplots(figsize=(11, 3.6), facecolor=BG); ax.set_facecolor(PAN)
ax.specgram(x+1e-9*np.random.randn(len(x)), NFFT=4096, Fs=fs, noverlap=3072, cmap='magma', vmin=-120, vmax=-30); ax.set_ylim(0, 6000)
ax.set_xlabel('s', color=MUT); ax.set_ylabel('Hz', color=MUT); ax.tick_params(colors=MUT)
ax.set_title('Demo: piano, bright grand, honky-tonk, Wurlitzer, Wurlitzer bark, Rhodes, Rhodes bell, clavinet', color=FG, fontsize=10)
f.tight_layout(); f.savefig(f'{out}/demo_spectrogram.png', dpi=120, facecolor=BG)
