#!/usr/bin/env python3
"""docs/waveguide/*.png from the offline demo render: python3 make_figures.py demo.wav ../../docs/waveguide"""
import sys, wave, numpy as np
import matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
w = wave.open(sys.argv[1]); fs = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, 2)[:, 0].astype(float) / 32768; out = sys.argv[2]
plt.rcParams.update({'font.size': 10})
fig, ax = plt.subplots(2, 1, figsize=(11, 5.5), dpi=100, sharex=True)
t = np.arange(len(x)) / fs; ax[0].plot(t, x, lw=.3); ax[0].set_ylabel('amplitude')
ax[1].specgram(x, NFFT=2048, Fs=fs, noverlap=1536, cmap='magma', vmin=-120); ax[1].set_ylim(0, 8000); ax[1].set_ylabel('Hz'); ax[1].set_xlabel('s')
for t0, n in [(0, 'nylon'), (9.6, 'steel'), (15.6, 'harp'), (21.6, 'banjo'), (24.6, 'bass'), (26.6, 'violin'), (39.6, 'cello'), (46.6, 'pad')]: ax[0].axvline(t0, color='k', lw=.5, ls=':'); ax[0].text(t0 + .1, 0.9, n, fontsize=8, va='top')
fig.tight_layout(); fig.savefig(out + '/demo_spectrogram.png'); plt.close(fig)
# the bowed string: waveform of a sustained violin note and the friction table
fig, ax = plt.subplots(1, 3, figsize=(12, 3.4), dpi=100)
seg = x[int(27.0 * fs):int(27.0 * fs + 0.02 * fs)]; ax[0].plot(np.arange(len(seg)) / fs * 1000, seg, lw=1); ax[0].set_xlabel('ms'); ax[0].set_title('violin E5, sustained: stick-slip waveform')
dv = np.linspace(-1, 1, 400)
for p, c in [(0.1, 'C0'), (0.5, 'C1'), (0.9, 'C2')]:
    sl = 5 - 4 * p; l = (np.abs(dv * sl) + 0.75) ** 2; tb = np.minimum(1, 1 / (l * l)); ax[1].plot(dv, dv * tb, c, label=f'pressure {p}')
ax[1].set_xlabel('velocity difference bow - string'); ax[1].set_ylabel('friction output'); ax[1].legend(fontsize=8); ax[1].set_title('bow friction table')
a = x[int(0.3 * fs):int(1.3 * fs)]; S = np.abs(np.fft.rfft(a * np.hanning(len(a)))); f = np.fft.rfftfreq(len(a), 1 / fs)
ax[2].plot(f, 20 * np.log10(S / S.max() + 1e-6), lw=.6); ax[2].set_xlim(0, 4000); ax[2].set_ylim(-100, 3); ax[2].set_xlabel('Hz'); ax[2].set_ylabel('dB'); ax[2].set_title('nylon guitar, first chord note: partials')
fig.tight_layout(); fig.savefig(out + '/string_models.png'); plt.close(fig)
