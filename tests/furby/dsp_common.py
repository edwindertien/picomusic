import subprocess, os, numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); FS = 44100
def build():
    r = subprocess.run(['bash', os.path.join(HERE, 'stage.sh'), os.path.join(HERE, '..', 'src')], capture_output=True, text=True); assert r.returncode == 0, r.stderr
    r = subprocess.run(['g++', '-std=gnu++17', '-O2', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-unused-variable', '-Wno-type-limits',
                        '-DFIRST_NOTE=0', '-DBANK_KEYS=128', '-I', os.path.join(HERE, 'mock'), '-I', os.path.join(HERE, 'stage'),
                        os.path.join(HERE, 'probe.cpp'), os.path.join(HERE, 'stage/wavetable.cpp'),
                        os.path.join(HERE, 'mock/mock_globals.cpp'), os.path.join(HERE, 'mock/mock_globals2.cpp'), '-o', os.path.join(HERE, 'build_probe')],
                       capture_output=True, text=True)
    if r.returncode or 'warning' in r.stderr: print(r.stderr[:2000])
    assert r.returncode == 0
def probe(script):
    r = subprocess.run([os.path.join(HERE, 'build_probe')], input=script, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-1500:]
    return r.stdout
def read_stereo(path): return np.fromfile(path, dtype=np.int16).reshape(-1, 2).astype(float)
