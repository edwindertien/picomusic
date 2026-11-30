"""README figures for the Omni: sweep tables + phaser response, brass swell and bass filter envelope spectrograms.
usage: make_figures.py DATA_DIR demo.wav OUT_DIR"""
import sys, numpy as np, matplotlib
matplotlib.use('Agg'); import matplotlib.pyplot as plt
from scipy.io import wavfile
data, wav, out = sys.argv[1], sys.argv[2], sys.argv[3]; fs = 44100
plt.rcParams.update({'font.size': 9, 'figure.dpi': 130})
tab = np.loadtxt(f'{data}/omni_tab.txt')
vcf, pha = tab[:, 1], tab[:, 2]
# 1. cutoff tables and phaser response at three sweep positions
fig, ax = plt.subplots(1, 3, figsize=(11, 3.2))
fc = 2 * np.arcsin(vcf / 2) * fs / (2 * np.pi) / 1  # f = 2 sin(pi fc/fs) -> fc = fs/pi * asin(f/2)
fc = fs / np.pi * np.arcsin(np.minimum(vcf / 2, 1))
ax[0].semilogy(np.arange(256), fc); ax[0].set_title('filter cutoff table (brass, bass section)'); ax[0].set_xlabel('table step'); ax[0].set_ylabel('Hz'); ax[0].grid(alpha=.3)
w = np.linspace(20, 16000, 3000)
z1 = np.exp(-1j * 2 * np.pi * w / fs)
for idx, c in [(40, 'C0'), (128, 'C1'), (215, 'C2')]:
    a = pha[idx]; A = (a + z1) / (1 + a * z1); H = 0.5 * np.abs(1 + A ** 6)
    ax[1].semilogx(w, 20 * np.log10(H + 1e-6), label=f'step {idx}', color=c)
ax[1].set_ylim(-40, 3); ax[1].set_title('phaser response (mix 100 %, no feedback)'); ax[1].set_xlabel('Hz'); ax[1].set_ylabel('dB'); ax[1].legend(); ax[1].grid(alpha=.3, which='both')
for idx, c in [(128, 'C1')]:
    for fb in (0.0, 0.5, 0.85):
        a = pha[idx]; A = (a + z1) / (1 + a * z1); G = A ** 6; Hh = 0.5 * np.abs(1 + G / (1 - fb * G))
        ax[2].semilogx(w, 20 * np.log10(Hh + 1e-6), label=f'feedback {fb}')
ax[2].set_ylim(-40, 25); ax[2].set_title('feedback deepens the peaks (step 128)'); ax[2].set_xlabel('Hz'); ax[2].legend(); ax[2].grid(alpha=.3, which='both')
plt.tight_layout(); plt.savefig(f'{out}/sweeps.png'); plt.close()
# 2. brass swell and bass filter envelope
fig, ax = plt.subplots(1, 2, figsize=(11, 3.4))
for k, (fn, title) in enumerate([('omni_brass', 'Brass: the filter swells open after the key (C3)'), ('omni_bass', 'Bass section: the filter closes (C2)')]):
    x = np.fromfile(f'{data}/{fn}.f32', dtype=np.float32)
    ax[k].specgram(x, NFFT=2048, Fs=fs, noverlap=1536, cmap='magma', vmin=-110, vmax=-20); ax[k].set_ylim(0, 6000)
    ax[k].set_title(title); ax[k].set_xlabel('s'); ax[k].set_ylabel('Hz')
plt.tight_layout(); plt.savefig(f'{out}/envelopes.png'); plt.close()
# 3. demo spectrogram
sr, d = wavfile.read(wav); x = d[:, 0].astype(float) / 32768
fig, ax = plt.subplots(figsize=(11, 3.4)); ax.specgram(x, NFFT=4096, Fs=sr, noverlap=3072, cmap='magma', vmin=-110, vmax=-20); ax.set_ylim(0, 8000)
ax.set_title('demo: strings + slow phaser | swirl | brass | strings + brass | bass + strings | synth bass'); ax.set_xlabel('s'); ax.set_ylabel('Hz')
for t in (10.6, 18.8, 24.6, 32.4, 38.2): ax.axvline(t, color='w', lw=.6, alpha=.6)
plt.tight_layout(); plt.savefig(f'{out}/demo_spectrogram.png'); plt.close()
