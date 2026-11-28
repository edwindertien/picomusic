#!/usr/bin/env python3
"""tools/furby/fetch_furbysounds.py: file selection from archive.org metadata, safe unzip, and the whole pipeline from a local zip
(the download itself needs the network and is not tested here)."""
import os, sys, tempfile, zipfile, wave, subprocess, re
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = next(d for d in (os.path.join(HERE, '..', 'tools'), os.path.join(HERE, 'tools'), os.path.join(HERE, '..', '..', 'tools', 'furby')) if os.path.exists(os.path.join(d, 'fetch_furbysounds.py')))
sys.path.insert(0, TOOLS)
import fetch_furbysounds as F
fails = 0
def check(c, msg):
    global fails
    if not c: fails += 1; print('  FAIL:', msg)

# ---- selection
M = lambda *names: {'files': [dict(name=n, size='100', md5='x', source='original') for n in names] + [dict(name='furbysounds_meta.xml', source='metadata'), dict(name='furbysounds_archive.torrent', source='metadata')]}
k, f = F.select_files(M('a.wav', 'b.WAV', 'all.zip', 'c.mp3')); check(k == 'wav' and [x['name'] for x in f] == ['a.wav', 'b.WAV'], 'wavs win over zip/mp3: %s' % k)
k, f = F.select_files(M('Furby Sounds.zip', 'cover.jpg')); check(k == 'zip' and len(f) == 1, 'zip when there are no wavs: %s' % k)
k, f = F.select_files(M('x.mp3', 'y.ogg')); check(k == 'audio' and len(f) == 2, 'lossy audio as the last resort: %s' % k)
k, f = F.select_files(M('readme.txt')); check(k == 'none', 'nothing usable')
k, f = F.select_files({'files': [{'name': 'a.wav', 'source': 'derivative'}]}); check(k == 'wav', 'derived wav still counts')

# ---- safe unzip
with tempfile.TemporaryDirectory() as d:
    z = os.path.join(d, 'evil.zip')
    with zipfile.ZipFile(z, 'w') as zf: zf.writestr('good/ok.wav', b'x'); zf.writestr('../escaped.wav', b'x'); zf.writestr('__MACOSX/._ok.wav', b'x')
    out = os.path.join(d, 'out'); os.makedirs(out)
    n = F.safe_extract(z, out)
    check(n == 1 and os.path.exists(os.path.join(out, 'good', 'ok.wav')) and not os.path.exists(os.path.join(d, 'escaped.wav')), 'zip slip and resource forks are refused (%d files)' % n)

# ---- the whole pipeline from a zip of three synthetic "speech" sounds
def vowel(path, f0, formants, secs=0.5, sr=22050):
    t = np.arange(int(secs * sr)) / sr; ph = np.cumsum(f0 * (1 + 0.05 * np.sin(2 * np.pi * 5 * t)) / sr)
    y = sum(np.sin(2 * np.pi * h * ph) / h * sum(np.exp(-((h * f0 - fc) / 120.0) ** 2) for fc in formants) for h in range(1, 40))
    y = y / (np.abs(y).max() + 1e-9) * 0.5 * np.minimum(1, np.minimum(t, secs - t) / 0.03) + np.random.RandomState(1).randn(len(t)) * 0.003
    with wave.open(path, 'wb') as w: w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr); w.writeframes((y * 32767).astype('<i2').tobytes())
with tempfile.TemporaryDirectory() as d:
    src = os.path.join(d, 'src'); os.makedirs(src)
    for nm, f0, fm in (('AH', 180, (800, 1200)), ('EE', 220, (300, 2300)), ('OO', 150, (350, 800))): vowel(os.path.join(src, nm + '.wav'), f0, fm)
    z = os.path.join(d, 'furbies.zip')
    with zipfile.ZipFile(z, 'w') as zf:
        for fn in os.listdir(src): zf.write(os.path.join(src, fn), 'Furby Sounds/' + fn)
    rom = os.path.join(d, 'rom.h'); keys = os.path.join(d, 'keys.txt')
    r = F.main(['--zip', z, '--samples', os.path.join(d, 'samples'), '--out', rom, '--listing', keys, '--jobs', '1'])
    t = open(rom).read()
    check(r == 0 and 'FURBY_N_UNITS' in t and re.search(r'FURBY_N_UNITS\s+3', t), 'ROM with 3 units written')
    check(re.search(r'FURBY_N_SEGS\s+(\d+)', t) and int(re.search(r'FURBY_N_SEGS\s+(\d+)', t).group(1)) >= 3, 'syllable table written')
    check(os.path.exists(keys) and len(open(keys).read().splitlines()) == 3, 'key listing written')
    check('"AH"' in t and '"EE"' in t and '"OO"' in t, 'unit names come from the file names')
    # offline --dir mode, --no-build
    check(F.main(['--dir', src, '--no-build']) == 0, '--dir with --no-build')
print('FETCH TESTS: %s (%d failures)' % ('FAIL' if fails else 'PASS', fails)); sys.exit(1 if fails else 0)
