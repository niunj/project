"""Linux GPU integration check. Run under an interactive Qt display."""
from pathlib import Path
import subprocess
import sys
import re

ROOT=Path(__file__).resolve().parents[1]
PLAN=ROOT/'models/Terrain/Regions/kaikoura/semantic/roam.json'


def check(binary):
    for args in ([],['--shared-gpu']):
        log=subprocess.run([binary,*args,PLAN,'--frames','8'],cwd=ROOT,timeout=150,
                           text=True,capture_output=True,check=True).stderr
        print(log,flush=True)
        assert 'completed 8 presentations' in log and 'JPEG' not in log
        if args:
            child=re.search(r'Vulkan shared viewport presented, worker (\d+)',log)
            assert child and not Path('/proc',child[1]).exists(), 'GPU worker was not retired'
        else:
            assert 'Earth roam presented on' in log and 'solid fallbacks 0' in log


if __name__=='__main__':
    check(str(Path(sys.argv[1]).resolve()))
