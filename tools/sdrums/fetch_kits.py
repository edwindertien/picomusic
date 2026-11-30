#!/usr/bin/env python3
"""Download free drum-machine kits (oramics/sampled, https://github.com/oramics/sampled) and build the USER ROM from them.

    python3 tools/sdrums/fetch_kits.py                       LM-2 CR-78 MRK-2 TR-505 (default)
    python3 tools/sdrums/fetch_kits.py LM-2 TR-505

The samples are saved under tools/sdrums/samples/<kit>/ (git-ignored) and the licence/source line of every kit is printed.  The
repository labels them "Public Domain", but they are recordings of commercial machines (LinnDrum, Roland, Maestro ...) whose
provenance this tool cannot verify: that is why they are fetched on YOUR machine, written to a git-ignored header and never committed."""
import sys, os, json, urllib.request
HERE = os.path.dirname(os.path.abspath(__file__)); BASE = 'https://raw.githubusercontent.com/oramics/sampled/master/DM/'
def get(url): 
    with urllib.request.urlopen(url, timeout=60) as r: return r.read()
def main():
    kits = sys.argv[1:] or ['LM-2', 'CR-78', 'MRK-2', 'TR-505']; dirs = []
    for k in kits:
        meta = json.loads(get(f'{BASE}{k}/sampled.instrument.json')); d = os.path.join(HERE, 'samples', k); os.makedirs(d, exist_ok=True)
        print(f"{k}: {meta.get('description')}  licence: {meta.get('license')}  source: {meta.get('source')}")
        for f in meta['files']:
            p = os.path.join(d, f)
            if not os.path.exists(p): open(p, 'wb').write(get(f'{BASE}{k}/samples/{f}'))
        dirs.append(d)
    print('\nbuilding the ROM ...\n'); os.execv(sys.executable, [sys.executable, os.path.join(HERE, 'build_rom.py')] + dirs)
if __name__ == '__main__': main()
