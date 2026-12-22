"""Extract the specified public sample subset into a staging directory for review."""
import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET
import zipfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('input',type=Path)
parser.add_argument('output',type=Path)
args=parser.parse_args()
root=args.output
lock=json.loads((root/'sources.lock.json').read_bytes())


def put(name,raw):
    (root/name).parent.mkdir(exist_ok=True,parents=True)
    (root/name).write_bytes(raw)
    lock['sha256'][name]=hashlib.sha256(raw).hexdigest()


archive=args.input/'usgs.zip'
if hashlib.sha256(archive.read_bytes()).hexdigest()!=lock['archive_sha256']:
    raise ValueError('unexpected USGS archive')
with zipfile.ZipFile(archive) as z:
    for key,part in [('axis.nic4','Wavelengths_NIC4'),('sand.ottawa.ir','Quartz_GDS74_Sand_Ottawa_NIC4cb_AREF'),
                     ('mineral.diaspore.ir','Diaspore_HS416.3B_NIC4bbu_AREF'),
                     ('mineral.garnet.ir','Andradite_NMNH113829_Garnet_NIC4bbb_AREF'),
                     ('mineral.rectorite.ir','Rectorite_RAr-1_NIC4bb_AREF')]:
        name,=[s for s in z.namelist() if part in s]
        path='usgs/'+Path(name).name
        put(path,z.read(name))
        lock['samples'][key]=path

book=args.input/'aqua.xlsx'
lock['aqua_workbook_sha256']=hashlib.sha256(book.read_bytes()).hexdigest()
with zipfile.ZipFile(book) as z:
    for b in (1,6,7,20,22,24,31,32):
        sheet=ET.fromstring(z.read(f'xl/worksheets/sheet{b+1}.xml'))
        rows=[[c.text for c in row.findall('.//{*}v')] for row in sheet.findall('.//{*}row')][1:]
        pts=[(float(x),float(y)) for _,ch,x,y in rows if ch=='1']
        put(f'aqua/{b}.csv',''.join(f'{x},{y}\n' for x,y in sorted(pts)).encode())
for file in (root/'atmosphere').iterdir():
    if file.suffix in ('.bin','.json'):
        lock['sha256']['atmosphere/'+file.name]=hashlib.sha256(file.read_bytes()).hexdigest()
(root/'sources.lock.json').write_text(json.dumps(lock,indent=2,sort_keys=True)+'\n')
