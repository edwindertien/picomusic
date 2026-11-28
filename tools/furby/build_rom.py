#!/usr/bin/env python3
"""
build_rom.py -- turn a folder of WAV files into the Furby ROM (one key per file).

  python3 tools/furby/build_rom.py /path/to/wavs                      -> firmware/furby/furby_rom.h
  python3 tools/furby/build_rom.py /path/to/wavs --out my_rom.h  (default: firmware/furby/furby_rom_user.h, which the firmware prefers over the demo ROM and git ignores) --listing units.txt
  python3 tools/furby/build_rom.py /path/to/wavs --order units.txt    (your own key order, one name per line)
  python3 tools/furby/build_rom.py /path/to/wavs --preview preview/   (also writes the LPC resynthesis of each unit as WAV)

Keys are assigned in order: MIDI notes 36..96 = the units of bank 0, the next 61 are bank 1 (BANK knob), ...
Default order: spoken sounds A-Z first, then SFX_*, SING_* and the rest.
"""
import argparse, glob, os, sys, multiprocessing as mp
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import furbylpc as L
import rom_format as R

def one(args):
    path, norm = args
    y = L.prepare(path); F = L.analyse(y); L.fit_gain(F, y)
    if norm: L.normalise(F, L.synth(F))
    F = L.trim_silence(F)
    return os.path.basename(path)[:-4], F

def sort_key(name):
    n = name.upper()
    return (1 if n.startswith('SFX_') else 2 if n.startswith('SING_') else 3 if n.startswith('SFX') else 0, n)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('wavdir'); ap.add_argument('--out', default=os.path.join(HERE, '..', '..', 'firmware', 'furby', 'furby_rom_user.h'))
    ap.add_argument('--listing', help='write the key listing (note, name, seconds) to this text file')
    ap.add_argument('--order', help='text file, one unit name per line: keys are assigned in this order')
    ap.add_argument('--no-normalise', action='store_true'); ap.add_argument('--preview', help='folder for the resynthesised WAVs')
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    a = ap.parse_args()
    files = sorted(glob.glob(os.path.join(a.wavdir, '**', '*.wav'), recursive=True))
    files = [f for f in files if '__MACOSX' not in f and not os.path.basename(f).startswith('._')]
    if not files: sys.exit('no .wav files in %s' % a.wavdir)
    print('%d files, %d jobs ...' % (len(files), a.jobs), flush=True)
    with mp.Pool(a.jobs) as p: res = p.map(one, [(f, not a.no_normalise) for f in files])
    d = dict(res)
    if a.order:
        names = [l.strip() for l in open(a.order) if l.strip() and l.strip() in d]
        names += [n for n in sorted(d, key=sort_key) if n not in names]
    else: names = sorted(d, key=sort_key)
    units = []
    for n in names:
        b = R.pack_unit(d[n]); units.append((n[:15], b))
    R.write_header(a.out, units, demo=False, lat_hz=L.SR, hop=L.HOP, order=L.ORDER)
    tot = sum(len(b) for _, b in units)
    print('%d units, %d frames, %.1f KB  ->  %s' % (len(units), tot // R.FRAME_BYTES, tot / 1024, a.out))
    if a.listing:
        with open(a.listing, 'w') as f:
            for i, (n, b) in enumerate(units):
                f.write('bank %d  note %3d  %-16s %.2f s\n' % (i // 61, 36 + i % 61, n, len(b) // R.FRAME_BYTES / L.FPS))
    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
        for n, b in units: L.write_wav(os.path.join(a.preview, n + '.wav'), L.synth(R.unpack_unit(b)))

if __name__ == '__main__': main()
