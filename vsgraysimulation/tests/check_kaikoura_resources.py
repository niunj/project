"""Compare fresh-process SDK results with persistence disabled, cold, warm and invalidated."""
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile


def check(prefix):
    scene = 'models/Terrain/Regions/kaikoura/semantic/detail.vscene.json'
    topic = 'config/earth/kaikoura-detail.topic.json'
    with tempfile.TemporaryDirectory(prefix='kaikoura-reuse-') as scratch:
        root = Path(scratch)
        db = root/'cache'
        app = root/'probe'
        subprocess.run(['c++','-std=c++20','-O2',str(Path(__file__).with_name('kaikoura_resource_probe.cpp')),
                        '-I'+str(prefix/'include'),'-L'+str(prefix/'lib'),'-Wl,-rpath,'+str(prefix/'lib'),
                        '-lvoxel_engine','-o',str(app)],check=True)
        env = dict(os.environ,VSGRAYSIM_RESOURCE_DIR=str(db),VSGRAYSIM_RESOURCE_MIB='2048',
                   VSGRAYSIM_SYNC_IMAGERY='1')
        results = {}
        def run(label):
            path = root/label
            source = topic if label=='simulation' else scene
            config = env if label!='disabled' else dict(env,VSGRAYSIM_RESOURCE_DIR='')
            subprocess.run([str(app),source,str(path)],check=True,env=config,stdout=subprocess.DEVNULL)
            # Decoder jobs may finish during process shutdown. Keep the live
            # counters distinct from the committed count after all threads exit.
            data = map(int,path.with_suffix('.stats').read_text().split())
            row = dict(zip(('ground_hits','hits','builds','corrupt','bypass'),data))
            if label!='disabled':
                with sqlite3.connect(db/'resources.sqlite3') as conn:
                    row['products_after_exit'] = conn.execute('SELECT count(*) FROM products').fetchone()[0]
                conn.close()
            for key in ('rgba','hits'):
                value = path.with_suffix('.'+key).read_bytes()
                if label!='disabled' and value!=(root/('disabled.'+key)).read_bytes():
                    raise RuntimeError(f'{label}: {key} mismatch')
                row[key+'_sha256'] = hashlib.sha256(value).hexdigest()
            if label!='disabled' and (row['corrupt'] or row['bypass']):
                raise RuntimeError(f'{label}: unexpected fallback {row}')
            results[label] = row
        for label in ('disabled','cold','warm','simulation'):
            run(label)
        if not results['cold']['builds'] or any(results[k]['builds'] or not results[k]['hits']
                                                for k in ('warm','simulation')):
            raise RuntimeError(f'reuse failed {results}')
        with sqlite3.connect(db/'resources.sqlite3') as connection:
            results['products'] = connection.execute(
                'SELECT category,count(*),sum(size) FROM products GROUP BY category').fetchall()
            plants = [(count, size) for category, count, size in results['products']
                      if category == 'vegetation.crownTransport']
            if not plants or plants[0][0] < 2 or plants[0][1] % (161 * 4):
                raise RuntimeError('expected tiled vegetation transfer with 80 pairs and sky per crown')
            source, = connection.execute("""SELECT path FROM dependencies JOIN products ON product=id
                WHERE category='voxel.building' AND path LIKE '%-facade.png'
                GROUP BY path HAVING count(*)=1 ORDER BY path LIMIT 1""").fetchone()
        connection.close()
        subprocess.run([str(prefix/'bin/voxel_resources'),'invalidate',source],env=env,check=True,
                       stdout=subprocess.DEVNULL)
        run('incremental')
        if results['incremental']['builds']!=1:
            raise RuntimeError('invalidating one unshared facade must rebuild only its building')
        print(json.dumps(results,indent=2))


if __name__=='__main__':
    check(Path(sys.argv[1]).resolve())
