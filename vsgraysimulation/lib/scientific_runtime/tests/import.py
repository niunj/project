"""Source locking, atomic publish, optional JPL format, and reference corruption."""
from pathlib import Path
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile

compiler,root,cli=map(Path,sys.argv[1:])
with tempfile.TemporaryDirectory() as wd:
    work=Path(wd)
    data=work/'data'
    shutil.copytree(root,data)
    local=work/'fixture.txt'
    local.write_text('Name: synthetic parser test\nX Units: Wavelength (micrometers)\n'
                     'Y Units: Reflectance (percent)\nNumber of X Values: 2\n0.8 40\n0.3 10\n')
    path=work/'release.db'
    env=dict(os.environ,VSGRAYSIM_SCIENCE_DB=str(path),VSGRAYSIM_RESOURCE_DIR=str(work/'cache'))
    cmd=[sys.executable,str(compiler),str(data),str(path),'--ecostress',str(local)]
    subprocess.run(cmd,check=True)
    output=subprocess.check_output([cli,'jpl.fixture','550'],env=env,text=True)
    if 'reflectance 0.25 [1]' not in output:
        raise RuntimeError(output)
    before=path.read_bytes()
    (data/'glass.csv').write_text('invalid')
    if subprocess.run(cmd,stderr=subprocess.PIPE).returncode==0 or path.read_bytes()!=before:
        raise RuntimeError('invalid sources were published')
    db=sqlite3.connect(path)
    db.execute("UPDATE gas_grid SET coefficients=zeroblob(length(coefficients)) WHERE band='lw'")
    db.commit()
    db.close()
    proc=subprocess.run([cli],env=env,capture_output=True,text=True)
    if proc.returncode==0 or 'reference release contents changed' not in proc.stderr:
        raise RuntimeError('invalid atmosphere accepted or unexpected error '+proc.stderr)
    path.write_bytes(before)
    db=sqlite3.connect(path)
    db.execute("UPDATE samples SET samples=zeroblob(length(samples)) WHERE id='cie.d65'")
    db.commit()
    db.close()
    proc=subprocess.run([cli],env=env,capture_output=True,text=True)
    if proc.returncode==0 or 'reference release contents changed' not in proc.stderr:
        raise RuntimeError('invalid reference accepted or unexpected error '+proc.stderr)
