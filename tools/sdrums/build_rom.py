#!/usr/bin/env python3
"""Build the USER sample ROM (firmware/sdrums/sdrums_rom_user.h) from folders of WAV files.

    python3 tools/sdrums/build_rom.py samples/LM-2 samples/CR-78 ...          one kit per folder (the folder name is the kit name)
    python3 tools/sdrums/build_rom.py --max-kb 2400 --out path.h folder ...

Which file plays which instrument is decided by keywords in the file name (see RULES below: kick, snare, tom-l/m/h, rim/stick/block,
clap, cowb, hihat-closed, hihat-open, crash/cymbal/ride, clave, cabasa/tamb/maracas/guiro, conga-l/m/h ...). A folder may hold a kit.json
that overrides single instruments:   {"name": "MyKit", "BD": "my-kick.wav", "SD": ["snare.wav", 1.0], "send": {"SD": 1.0, "CP": 0.5}}
(the optional second number is a pitch ratio: 0.8 = a bit lower).  Instruments with no matching file are made from a related file by
resampling (tom -> three toms, conga -> three congas ...); the clap is synthesised if the folder has none.  The report says what was done.

The result is NOT meant to be committed: .gitignore lists sdrums_rom_user.h.  Whatever you put in it is your responsibility
(check the licence of every sample)."""
import sys, os, re, json, argparse
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import romlib as R

# per instrument: ordered (regex on the lower-case file stem, pitch ratio).  First regex that matches a file wins.
RULES = {
 'BD': [(r'^(kick|bd|bassdrum|bass-drum)$', 1), (r'kick(?!.*(alt|accent))', 1), (r'kick|bd|bass', 1)],
 'SD': [(r'^(snare|sd)$', 1), (r'snare-m', 1), (r'snare(?!.*(accent|-l|-h))', 1), (r'snare|sd', 1)],
 'LT': [(r'tom-l$|tom-l[^l]|tom-low|lowtom|tom1', 1), (r'tom-ll', 1), (r'^tom$|tom(?!-)', 0.75), (r'conga|bongo', 0.55), (r'kick', 2.0)],
 'MT': [(r'tom-m|tom-mid|midtom|tom2', 1), (r'^tom$|tom(?!-)', 1), (r'conga|bongo', 0.75), (r'kick', 2.6)],
 'HT': [(r'tom-h$|tom-h[^h]|tom-high|hightom|tom3', 1), (r'tom-hh', 1), (r'^tom$|tom(?!-)', 1.4), (r'bongo-h|conga|bongo', 1.0), (r'kick', 3.4)],
 'RS': [(r'rim', 1), (r'stick-m|stick(?!-)', 1), (r'block|woodblock', 1), (r'stick', 1)],
 'CP': [(r'clap', 1)],
 'CB': [(r'cowb(?!.*-l)|cowbell', 1), (r'cowb', 1), (r'block', 0.8), (r'clave', 0.6)],
 'CH': [(r'^(hihat-closed|hh-?closed|closedhat|tr505-hihat-closed|hihat-closed-short)$', 1), (r'hihat-closed-short', 1), (r'closed(?!.*long)', 1), (r'^hihat$|hihat-metal|^hh$', 1), (r'hihat(?!.*open)', 1)],
 'OH': [(r'hihat-open|hh-?open|open', 1), (r'hihat-closed-long', 1), (r'hihat-accent', 1)],
 'CY': [(r'crash', 1), (r'cymbal$|cymbal(?!-)|cymball-long|cymball', 1), (r'ride', 1)],
 'CL': [(r'clave', 1), (r'stick-h', 1), (r'block', 1.3), (r'rim', 1.5)],
 'MA': [(r'maraca|cabasa', 1), (r'tamb-short|tamb(?!-long)', 1), (r'guiro-short|shaker', 1), (r'tamb|guiro', 1), (r'hihat-closed|hihat', 1)],
 'LC': [(r'conga-l$|conga-l[^l]|conga-low', 1), (r'conga-ll', 1), (r'bongo-l', 0.8), (r'conga|bongo', 0.8)],
 'MC': [(r'conga-m|conga-mid', 1), (r'conga(?!-)', 1), (r'conga-l', 1.25), (r'bongo|timbal', 0.9)],
 'HC': [(r'conga-h$|conga-h[^h]|conga-high', 1), (r'conga-hh', 1), (r'bongo-h', 1), (r'conga|bongo', 1.25)],
}
MAX_S = {'BD': 0.8, 'SD': 0.8, 'LT': 0.8, 'MT': 0.8, 'HT': 0.8, 'RS': 0.3, 'CP': 0.6, 'CB': 0.6, 'CH': 0.25, 'OH': 0.9, 'CY': 1.6,
         'CL': 0.3, 'MA': 0.4, 'LC': 0.6, 'MC': 0.6, 'HC': 0.6}

def synth_clap(rng=np.random.default_rng(5)):
    n = int(0.45 * R.FS); t = np.arange(n) / R.FS; x = np.zeros(n)
    for k, t0 in enumerate([0, 0.009, 0.018, 0.027]):
        i0 = int(t0 * R.FS); m = n - i0; env = np.exp(-np.arange(m) / R.FS / (0.004 if k < 3 else 0.045))
        x[i0:] += rng.standard_normal(m) * env
    from scipy.signal import butter, sosfilt
    return sosfilt(butter(2, [900, 3200], 'bandpass', fs=R.FS, output='sos'), x)

def repitch(x, ratio):
    """play x back `ratio` times faster (pitch up by ratio) by resampling"""
    if abs(ratio - 1) < 1e-3: return x
    from scipy.signal import resample_poly
    from fractions import Fraction
    f = Fraction(1 / ratio).limit_denominator(200); return resample_poly(x, f.numerator, f.denominator)

def build_kit(folder, log):
    files = sorted(f for f in os.listdir(folder) if f.lower().endswith('.wav'))
    cfg = json.load(open(os.path.join(folder, 'kit.json'))) if os.path.exists(os.path.join(folder, 'kit.json')) else {}
    name = str(cfg.get('name', os.path.basename(os.path.normpath(folder))))[:8]
    stems = {f: os.path.splitext(f)[0].lower() for f in files}
    samples, sends = [], []
    for inst in R.INST:
        src, ratio, how = None, 1.0, ''
        if inst in cfg:
            v = cfg[inst]; f, ratio = (v, 1.0) if isinstance(v, str) else (v[0], float(v[1]))
            src, how = f, 'kit.json'
        else:
            for rx, rt in RULES.get(inst, []):
                hit = [f for f in files if re.search(rx, stems[f])]
                if hit: src, ratio, how = hit[0], float(rt), f'rule /{rx}/'; break
        if src is None:
            if inst == 'CP': x = synth_clap(); how = 'synthesised (no clap in the folder)'; src = '-'
            else: raise SystemExit(f'{folder}: nothing for {inst}; add a file or a kit.json entry')
        else:
            x, fs = R.read_wav(os.path.join(folder, src)); x = R.resample(x, fs)
        x = repitch(np.asarray(x, float), ratio)
        x = R.condition(x, max_s=MAX_S[inst]); samples.append(R.to_i16(x))
        sends.append(float(cfg.get('send', {}).get(inst, R.DEFAULT_SEND.get(inst, 0.0))))
        log.append(f'  {name:8s} {inst}  {src:24s} x{ratio:<5g} {len(x) / R.FS * 1000:5.0f} ms   {how}')
    return name, samples, sends

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('folders', nargs='+'); ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '..', '..', 'firmware', 'sdrums', 'sdrums_rom_user.h'))
    ap.add_argument('--max-kb', type=int, default=2400, help='refuse a ROM with more sample data than this (the Pico 2 has 4 MB of flash; the firmware itself needs about 0.2 MB, the demo kits 1.1 MB)')
    a = ap.parse_args(); log = []; kits = [build_kit(f, log) for f in a.folders]
    print('\n'.join(log)); kb = sum(len(s) for _, ss, _ in kits for s in ss) * 2 / 1024
    if kb > a.max_kb: raise SystemExit(f'{kb:.0f} KB of samples exceeds --max-kb {a.max_kb}: use fewer kits')
    if len(kits) > 32: raise SystemExit('at most 32 kits')
    R.write_header(a.out, kits, 'USER', 'User sample ROM built by tools/sdrums/build_rom.py from: ' + ', '.join(a.folders) + '. Not for the public repository.')
    print(f'\nwrote {os.path.abspath(a.out)}: {len(kits)} kits, {kb:.0f} KB of sample data')

if __name__ == '__main__': main()
