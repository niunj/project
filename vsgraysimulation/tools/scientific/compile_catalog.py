"""Compile a pinned, offline scientific reference release. No runtime downloads."""
import argparse
import csv
import hashlib
import io
import json
import math
import os
from pathlib import Path
import sqlite3
import struct
import tempfile


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def encode(values):
    return struct.pack('<%dd' % len(values), *values)


def ecostress(raw):
    """Import a local JPL text record. Never guess units or quantity."""
    header, rows = {}, []
    for line in raw.decode('latin1').splitlines():
        if ':' in line and not rows:
            k, v = line.split(':', 1)
            header[k.lower().strip()] = v.strip()
        elif line.strip() and line.strip()[0] in '+-.0123456789':
            x, y = line.split()
            rows.append((float(x), float(y)))
    axis = header['x units'].lower().replace('wavelength (','').rstrip(')')
    scale = {'micrometers': 1000, 'micrometres': 1000, 'microns': 1000,
             'nanometers': 1, 'nm': 1}.get(axis)
    units = header['y units'].lower().replace('(percent)', '%').replace('percent', '%')
    require(scale and header['name'] and len(rows)>=2 and len(rows) == int(header['number of x values']),
            'missing ECOSTRESS metadata or invalid row count')
    quantity = {'reflectance':'reflectance','transmittance':'transmittance',
                'emissivity':'emissivity'}.get(units.strip('% ').strip())
    require(quantity and units.count('%') <= 1, 'unsupported ECOSTRESS quantity')
    for field, value in [('first x value', rows[0][0]), ('last x value',rows[-1][0])]:
        if field in header:
            require(math.isclose(float(header[field]), value, rel_tol=1e-5), 'invalid '+field)
    if rows[0][0] > rows[-1][0]:
        rows.reverse()
    return (header, quantity, [x*scale for x, _ in rows],
            [y/(100 if '%' in units else 1) for _, y in rows])


def build(db, root, extras):
    lock = json.loads((root/'sources.lock.json').read_bytes())
    inputs = {k: (root/k).read_bytes() for k in lock['sha256']}
    for name, data in inputs.items():
        require(sha(data) == lock['sha256'][name], 'source digest mismatch '+name)
    release = sha(json.dumps([sha(Path(__file__).read_bytes().replace(b'\r\n',b'\n')), lock,
                              {k: sha(v) for k, v in extras.items()}], sort_keys=True).encode())
    db.executescript('''
        PRAGMA application_id=1448301105;
        PRAGMA user_version=2;
        CREATE TABLE gas_grid(band TEXT PRIMARY KEY, start_cm REAL, end_cm REAL, coefficients BLOB, provenance TEXT);
        PRAGMA foreign_keys=ON;
        CREATE TABLE release(id TEXT PRIMARY KEY);
        CREATE TABLE datasets(id TEXT PRIMARY KEY, source TEXT, edition TEXT, rights TEXT);
        CREATE TABLE sources(name TEXT PRIMARY KEY, sha256 TEXT, dataset TEXT REFERENCES datasets);
        CREATE TABLE samples(id TEXT PRIMARY KEY, source TEXT REFERENCES sources, quantity TEXT,
           unit TEXT, description TEXT, conditions TEXT, uncertainty REAL, grade TEXT,
           axis_source TEXT REFERENCES sources, wavelength_nm BLOB, thickness_mm BLOB, samples BLOB);
        CREATE TABLE validation(test TEXT PRIMARY KEY, observed REAL, reference REAL, tolerance REAL);
        CREATE TABLE constants(id TEXT PRIMARY KEY, value REAL, unit TEXT, dataset TEXT REFERENCES datasets);
    ''')
    db.execute('INSERT INTO release VALUES(?)', (release,))
    db.executemany('INSERT INTO datasets VALUES(?,?,?,?)', [
        ('usgs','https://doi.org/10.5066/F7RR1WDJ','splib07a','USGS, see NOTICE'),
        ('aqua','https://mcst.gsfc.nasa.gov/calibration/parameters','Aqua MODIS SBRS in-band','NASA MCST'),
        ('hitran','https://hitran.org/','HITRANonline snapshot, see manifest','derived coefficients, see NOTICE'),
        ('glass','SCHOTT N-BK7 p.1, see NOTICE','517642.251','selected nominal data'),
        ('si','https://www.bipm.org/en/publications/si-brochure','SI 9','defining constants'),
        ('ecostress','https://speclib.jpl.nasa.gov/','1.0','local use, original terms')])
    db.executemany('INSERT INTO constants VALUES(?,?,?,?)', [
        ('c',299792458,'m/s','si'), ('h',6.62607015e-34,'J s','si'), ('k',1.380649e-23,'J/K','si')])

    def check(name, value, reference, tol=0):
        require(abs(value-reference) <= tol, 'failed reference case '+name)
        db.execute('INSERT INTO validation VALUES(?,?,?,?)', (name, value, reference, tol))

    def source(name, dataset, data):
        db.execute('INSERT INTO sources VALUES(?,?,?)', (name, sha(data), dataset))

    def put(key, filename, quantity, description, x, y, conditions=None, axis=None,
            thickness=(), grade='reference'):
        require(len(x) >= 2 and len(x)*max(1,len(thickness)) == len(y), 'invalid shape '+key)
        require(all(math.isfinite(v) and v>0 for v in x) and
                all(a<b for a,b in zip(x,x[1:])), 'invalid axis '+key)
        require(all(math.isfinite(v) and (0<=v<=1 or (grade=='standard' and v>=0)
                or (v==-1 and filename.startswith('usgs/'))) for v in y), 'invalid sample '+key)
        db.execute('INSERT INTO samples VALUES(?,?,?,?,?,?,?,?,?,?,?,?)',
                   (key,filename,quantity,'1',description,json.dumps(conditions or {},sort_keys=True),
                    None,grade,axis,encode(x),encode(thickness),encode(y)))

    for filename in sorted(k for k in inputs if k.endswith('.csv') and k.startswith('cie/')):
        meta = next(k for k in inputs if k.startswith(filename+'_metadata'))
        info = json.loads(inputs[meta])
        dataset = info['identifier']['identifier']
        db.execute('INSERT INTO datasets VALUES(?,?,?,?)',
                   (dataset,'https://doi.org/'+dataset,info.get('metadataRevision','original'),info['rightsList'][0]['rightsURI']))
        for name in (filename,meta):
            source(name,dataset,inputs[name])
        rows = [list(map(float,r)) for r in csv.reader(io.StringIO(inputs[filename].decode()))]
        cols = list(zip(*rows))
        labels = ['d65'] if 'D65' in filename else ['x','y','z']
        require(all(len(r)==1+len(labels) for r in rows),'CIE columns')
        for case in info['datatableInfo']['validations']:
            values = json.loads(case['validationValue']) if case['validationType']=='sumOfColumns' else None
            if values:
                for i, v in enumerate(values):
                    check(filename+'.sum.'+str(i), math.fsum(cols[i]), v, 1e-8)
            elif case['validationType']=='sampleRow':
                i = int(case['validationParameter'])-1
                for j, v in enumerate(map(float, case['validationValue'].split(','))):
                    check(filename+'.row.'+str(j),rows[i][j],v)
        for i,label in enumerate(labels):
            put('cie.'+label,filename,'illuminant' if label=='d65' else 'observer',
                dataset,cols[0],cols[i+1],grade='standard')

    manifest = inputs['atmosphere/manifest.json']
    source('atmosphere/manifest.json','hitran',manifest)
    profiles = json.loads(manifest)
    require(profiles['profiles_K_atm']==[[288.15,1],[268.65,.692],[236.15,.351],[216.65,.119]],'gas table layers')
    for band, bounds in [('sw',[3330,10000]),('mw',[2000,3340]),('lw',[710,1250])]:
        meta = profiles['bands'][band]
        name = 'atmosphere/'+band+'.bin'
        blob = inputs[name]
        source(name,'hitran',blob)
        require(meta['limits_cm']==bounds and len(blob)==(bounds[1]-bounds[0])//10*4*16*2*4,
                'gas grid dimensions')
        require(all(math.isfinite(v) and v>=0 for v, in struct.iter_unpack('<f',blob)), 'invalid absorption')
        check(band+'.compression',meta['max_mean_transmission_error'],0,.01)
        db.execute('INSERT INTO gas_grid VALUES(?,?,?,?,?)',(band,*bounds,blob,manifest.decode()))
    for band in [1,6,7,20,22,24,31,32]:
        name = f'aqua/{band}.csv'
        source(name,'aqua',inputs[name])
        x,y = zip(*(map(float,r) for r in csv.reader(io.StringIO(inputs[name].decode()))))
        check(name+'.peak',max(y),1)
        put('aqua.'+str(band),name,'response',f'Aqua MODIS band {band}, detector 1 (SBRS)',x,y,
            {'workbook':lock['aqua_workbook_sha256'],'interval':'in-band, 1% endpoints'})
    for key, name in lock['samples'].items():
        source(name,'usgs',inputs[name])
    for key, name in lock['samples'].items():
        if key.startswith('axis.'):
            continue
        header,*data = inputs[name].decode().splitlines()
        axis = lock['samples']['axis.nic4' if 'NIC4' in header else 'axis.asd' if 'ASDFRa' in header else 'axis.beck']
        require('AREF' in header and ('ASDFRa' in header or 'BECKa' in header or 'NIC4' in header),header)
        x = [float(v)*1000 for v in inputs[axis].decode().splitlines()[1:]]
        y = [-1 if float(v)<-1e30 else float(v) for v in data]
        put(key,name,'reflectance',header.strip(),x,y,{'geometry':'see USGS sample record',
            'missing_channels':y.count(-1)},axis)
        if key=='road.asphalt':
            check('GDS376.first',y[0],0.054640587)
    source('glass.csv','glass',inputs['glass.csv'])
    rows = list(csv.reader(io.StringIO(inputs['glass.csv'].decode())))[1:]
    x, thin, thick = zip(*(map(float,r) for r in rows))
    check('N-BK7.1530.25',thick[x.index(1530)],.980)
    put('glass.nbk7','glass.csv','internal_transmittance','SCHOTT N-BK7',x,thin+thick,
        {'interfaces':False},thickness=[10,25],grade='nominal')
    for key,data in sorted(extras.items()):
        header,quantity,x,y = ecostress(data)
        source(key,'ecostress',data)
        put(key,key,quantity,header['name'],x,y,header,grade='local')
    db.commit()
    require(db.execute('PRAGMA integrity_check').fetchone()==('ok',),'database integrity')
    print(release,db.execute('SELECT count(*) FROM samples').fetchone()[0],'spectra')


def fingerprint(db):
    # Pin the built-in numerical data and metadata independently of SQLite
    # layout, import order, and user-local ECOSTRESS additions.
    digest = hashlib.sha256()
    for query in [
        "SELECT band,start_cm,end_cm,coefficients,provenance FROM gas_grid ORDER BY band",
        "SELECT id,unit,value FROM constants ORDER BY id",
        """SELECT s.id,s.quantity,s.unit,s.description,d.source,d.edition,f.sha256,s.grade,
                  s.conditions,d.rights,s.uncertainty,s.wavelength_nm,s.thickness_mm,s.samples
           FROM samples s JOIN sources f ON s.source=f.name JOIN datasets d ON d.id=f.dataset
           WHERE s.grade!='local' ORDER BY s.id"""]:
        for row in db.execute(query):
            for field in row:
                if field is None:
                    field = b''
                elif isinstance(field, float):
                    field = struct.pack('<d',field)
                elif isinstance(field, str):
                    field = field.encode()
                digest.update(struct.pack('<Q',len(field)))
                digest.update(field)
    return digest.hexdigest()


def publish(root, output, files=(), header=None):
    extras = {'jpl.'+p.stem:p.read_bytes() for p in files}
    require(len(extras)==len(files),'duplicate JPL sample')
    output.parent.mkdir(parents=True,exist_ok=True)
    fd,tmp = tempfile.mkstemp(dir=output.parent)
    os.close(fd)
    try:
        db = sqlite3.connect(tmp)
        try:
            build(db,root,extras)
            if header:
                header.write_text('#define SCIENCE_REFERENCE_SHA256 "'+fingerprint(db)+'"\n')
        finally:
            db.close()
        os.replace(tmp,output)
    finally:
        Path(tmp).unlink(missing_ok=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('root',type=Path)
    p.add_argument('output',type=Path)
    p.add_argument('--ecostress',type=Path,nargs='+',default=[])
    p.add_argument("--header",type=Path)
    args = p.parse_args()
    publish(args.root,args.output,args.ecostress,args.header)
