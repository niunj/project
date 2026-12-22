"""Verify that assigning optical samples alone preserves the SDK frame and ground hits."""
from pathlib import Path
import hashlib
import json
import os
import sqlite3
import subprocess
import sys
import tempfile

prefix=Path(sys.argv[1]).resolve()
project=Path('models/Terrain/Regions/kaikoura/semantic/detail.vscene.json').resolve()
with tempfile.TemporaryDirectory(prefix='science-coast-') as scratch:
    work=Path(scratch)
    data=json.loads(project.read_text())
    db=prefix/'share/VoxelEngine/science/scientific.sqlite3'
    with sqlite3.connect(db.as_uri()+'?mode=ro',uri=True) as con:
        version=con.execute('SELECT id FROM release').fetchone()[0]
    con.close()
    def binding(key):
        return dict(sample=key,release=version,mode='engineering')
    # Test proxies only. No change to the source project or surveyed data.
    for obj in data['objects']:
        if obj['role']=='structure':
            obj['scientific_material']=binding('roof.shingle.dark')
        elif obj['role']=='terrain':
            obj['scientific_landcover']={'low vegetation':binding('grass.cheatgrass'),
                'tree cover':binding('tree.pine'),'built / bright mineral':binding('road.concrete'),
                'inferred open water':binding('water.coastal')}
    scenario=work/'test.json'
    scenario.write_text(json.dumps(data))
    probe=work/'probe'
    subprocess.run(['c++','-std=c++20',Path(__file__).with_name('kaikoura_resource_probe.cpp'),
                    '-I'+str(prefix/'include'),'-L'+str(prefix/'lib'),'-Wl,-rpath,'+str(prefix/'lib'),
                    '-lvoxel_engine','-o',probe],check=True)
    env=dict(os.environ,VSGRAYSIM_RESOURCE_DIR=str(work/'cache'),VSGRAYSIM_SYNC_IMAGERY='1')
    env.pop('VSGRAYSIM_SCIENCE_DB',None)
    before,after=work/'baseline',work/'bound'
    for args in ([probe,project,before],[probe,project,after,scenario]):
        subprocess.run(args,check=True,env=env,stdout=subprocess.DEVNULL)
    result={'release':version,'ground_hits':int(after.with_suffix('.stats').read_text().split()[0])}
    for ext in ('.hits','.rgba'):
        b=after.with_suffix(ext).read_bytes()
        if not b or b!=before.with_suffix(ext).read_bytes():
            raise RuntimeError('sensor-only binding changed '+ext)
        result[ext[1:]+'_sha256']=hashlib.sha256(b).hexdigest()
    with sqlite3.connect(work/'cache/resources.sqlite3') as con:
        count=con.execute("SELECT count(*) FROM products WHERE category='science.reflectance'").fetchone()[0]
        if count!=5:
            raise RuntimeError(f'expected 5 unique optical projections, got {count}')
        result['unique_projections']=count
    con.close()
    print(json.dumps(result,indent=2))
