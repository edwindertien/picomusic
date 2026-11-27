# The bank tool run from the REPOSITORY layout (tools/piano/ + firmware/piano/), not the flattened copy the other suites use.
# Regression: adpcm_tool.cpp once included "../src/piano_adpcm.h", which only exists in the flat layout, so the tool failed to build for users.
import os, sys, subprocess
root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
tool = os.path.join(root, "tools", "piano")
code = ("import sys; sys.path.insert(0, %r)\nfrom bankconf import core\n"
        "assert core.ROOT == %r, core.ROOT\nexe = core.ensure_adpcm_tool()\nassert __import__('os').path.exists(exe)\nprint('ok')\n") % (tool, root)
r = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True, cwd=root)
print(("PASS " if r.returncode == 0 and "ok" in r.stdout else "FAIL ") + "repository layout: the ADPCM encoder builds from tools/piano + firmware/piano", r.stderr.strip()[-300:])
sys.exit(r.returncode)
