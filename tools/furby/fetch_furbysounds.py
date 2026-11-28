#!/usr/bin/env python3
"""
fetch_furbysounds.py -- download the Furby sound files from archive.org and build the Furby ROM from them, in one go.

    python3 tools/furby/fetch_furbysounds.py                  # download, convert, write firmware/furby/furby_rom_user.h
    pio run -e furby -t upload                                # flash it (the firmware prefers furby_rom_user.h over the demo ROM)

What it does
  1. asks archive.org which files the item has (https://archive.org/details/furbysounds) and downloads the WAV files
     (or, if the item only has zip files, the zips, which it unpacks) into tools/furby/samples/furbysounds/
     -- files that are already there are not fetched again, and every download is checked against the size / MD5 archive.org lists;
  2. runs tools/furby/build_rom.py on them: denoise, 12-pole LPC analysis, pack, cut every sound into syllables
     -> firmware/furby/furby_rom_user.h (the firmware uses this file instead of the demo ROM; git ignores it)
     -> tools/furby/keys.txt (which key plays which sound)

Options
  --item NAME        another archive.org item (default: furbysounds)
  --samples DIR      where the downloads go (default: tools/furby/samples/furbysounds)
  --zip FILE         do not download: use this zip file (e.g. one you downloaded in your browser)
  --dir DIR          do not download: use the WAV files in this folder
  --list             only list what would be downloaded
  --no-build         download only
  --out FILE         ROM header to write (default firmware/furby/furby_rom_user.h)
  --order FILE       your own key order, one sound name per line (see build_rom.py)
  --jobs N           parallel analysis jobs
  --preview DIR      also write the LPC resynthesis of every sound as WAV (to hear what the chip will say)

LICENCE: the sounds are the manufacturer's (Hasbro / Tiger Electronics) and are copyrighted. They are for your own use: do not commit the generated
ROM (the .gitignore of this repository already keeps it out) and do not publish it. Only the Python needs the network; archive.org must be reachable.
Needs: python3, numpy, scipy (python3 -m pip install numpy scipy). ffmpeg only if the item has no WAV files and you want mp3/flac converted.
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, time, urllib.parse, urllib.request, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
UA = {'User-Agent': 'picomusic-fetch-furbysounds/1.0 (+https://archive.org/details/furbysounds)'}
AUDIO_FALLBACK = ('.flac', '.mp3', '.ogg', '.m4a', '.aif', '.aiff')


def http_json(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r:
        return json.load(r)


def select_files(meta):
    """Which files of an archive.org item to fetch. Returns (kind, [file dict]) with kind 'wav', 'zip' or 'audio'.
    Individual WAV files win over zips (a zip of the same files would only be a duplicate); the zips win over lossy audio."""
    files = [f for f in meta.get('files', []) if f.get('name') and not f['name'].endswith(('_meta.xml', '_files.xml', '_meta.sqlite', '.torrent'))
             and not f['name'].startswith('__ia_thumb') and f.get('source') != 'metadata']
    low = lambda f: f['name'].lower()
    wavs = [f for f in files if low(f).endswith('.wav')]
    if wavs: return 'wav', wavs
    zips = [f for f in files if low(f).endswith('.zip')]
    if zips: return 'zip', zips
    aud = [f for f in files if low(f).endswith(AUDIO_FALLBACK) and f.get('source', 'original') == 'original']
    if aud: return 'audio', aud
    return 'none', []


def md5_of(path):
    h = hashlib.md5()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''): h.update(chunk)
    return h.hexdigest()


def download(item, f, dest_dir):
    rel = f['name']
    dest = os.path.join(dest_dir, *rel.split('/'))
    size = int(f['size']) if str(f.get('size', '')).isdigit() else None
    if os.path.exists(dest) and (size is None or os.path.getsize(dest) == size): return dest, False
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    url = 'https://archive.org/download/%s/%s' % (urllib.parse.quote(item), urllib.parse.quote(rel))
    for attempt in range(1, 4):
        try:
            tmp = dest + '.part'
            with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=120) as r, open(tmp, 'wb') as out: shutil.copyfileobj(r, out)
            if size is not None and os.path.getsize(tmp) != size: raise IOError('size %d, expected %d' % (os.path.getsize(tmp), size))
            if f.get('md5') and md5_of(tmp) != f['md5']: raise IOError('MD5 mismatch')
            os.replace(tmp, dest); return dest, True
        except Exception as e:
            print('   attempt %d failed for %s: %s' % (attempt, rel, e))
            time.sleep(2 * attempt)
    sys.exit('could not download %s' % url)


def safe_extract(zpath, dest):
    """unzip, refusing entries that would land outside dest (zip slip) and skipping macOS resource forks"""
    base = os.path.realpath(dest); n = 0
    with zipfile.ZipFile(zpath) as z:
        for m in z.infolist():
            if m.is_dir() or '__MACOSX' in m.filename or os.path.basename(m.filename).startswith('._'): continue
            target = os.path.realpath(os.path.join(dest, m.filename))
            if not (target == base or target.startswith(base + os.sep)): print('   skipped unsafe entry %r' % m.filename); continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with z.open(m) as src, open(target, 'wb') as out: shutil.copyfileobj(src, out)
            n += 1
    return n


def to_wav(src, dst):
    if not shutil.which('ffmpeg'): sys.exit('%s is not a WAV file and ffmpeg is not installed to convert it' % src)
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', src, '-ac', '1', '-ar', '22050', dst], check=True)


def wav_files(folder):
    out = []
    for dp, _, fn in os.walk(folder):
        if '__MACOSX' in dp: continue
        out += [os.path.join(dp, f) for f in fn if f.lower().endswith('.wav') and not f.startswith('._')]
    return sorted(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--item', default='furbysounds'); ap.add_argument('--samples', default=os.path.join(HERE, 'samples', 'furbysounds'))
    ap.add_argument('--zip'); ap.add_argument('--dir'); ap.add_argument('--list', action='store_true'); ap.add_argument('--no-build', action='store_true')
    ap.add_argument('--out', default=os.path.join(ROOT, 'firmware', 'furby', 'furby_rom_user.h'))
    ap.add_argument('--order'); ap.add_argument('--preview'); ap.add_argument('--jobs', type=int)
    ap.add_argument('--listing', default=os.path.join(HERE, 'keys.txt'))
    a = ap.parse_args(argv)

    if a.dir:
        wavdir = a.dir
    else:
        os.makedirs(a.samples, exist_ok=True)
        if a.zip:
            print('using %s' % a.zip); n = safe_extract(a.zip, a.samples); print('%d files unpacked into %s' % (n, a.samples))
        else:
            print('asking archive.org about %s ...' % a.item)
            try: meta = http_json('https://archive.org/metadata/%s' % urllib.parse.quote(a.item))
            except Exception as e:
                sys.exit('could not reach archive.org (%s).\nDownload the item in your browser (https://archive.org/details/%s -> DOWNLOAD OPTIONS)\n'
                         'and run this script again with --zip FILE or --dir FOLDER.' % (e, a.item))
            kind, files = select_files(meta)
            if kind == 'none': sys.exit('no WAV, zip or audio files in the item: use --zip or --dir with files you downloaded yourself')
            total = sum(int(f['size']) for f in files if str(f.get('size', '')).isdigit())
            print('%d %s files, %.1f MB' % (len(files), kind, total / 1e6))
            if a.list:
                for f in files: print('  ', f['name'], f.get('size', '?'))
                return 0
            got = 0
            for i, f in enumerate(files, 1):
                path, fresh = download(a.item, f, a.samples); got += fresh
                if kind == 'zip': safe_extract(path, a.samples)
                if i % 25 == 0 or i == len(files): print('  %d / %d' % (i, len(files)))
            print('%d downloaded, %d already there' % (got, len(files) - got))
            if kind == 'audio':
                for f in files:
                    src = os.path.join(a.samples, *f['name'].split('/')); to_wav(src, os.path.splitext(src)[0] + '.wav')
        wavdir = a.samples
    wavs = wav_files(wavdir)
    if not wavs: sys.exit('no .wav files found in %s' % wavdir)
    print('%d WAV files in %s' % (len(wavs), wavdir))
    if a.no_build or a.list: return 0

    cmd = [sys.executable, os.path.join(HERE, 'build_rom.py'), wavdir, '--out', a.out, '--listing', a.listing]
    if a.order: cmd += ['--order', a.order]
    if a.preview: cmd += ['--preview', a.preview]
    if a.jobs: cmd += ['--jobs', str(a.jobs)]
    print('building the ROM (analysis takes a few minutes for ~180 files) ...')
    subprocess.run(cmd, check=True)
    print('\nROM: %s\nkeys: %s\nNext: pio run -e furby -t upload   (the firmware picks furby_rom_user.h automatically)' % (a.out, a.listing))
    print('Reminder: the sounds are copyrighted; keep the ROM out of public repositories.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
