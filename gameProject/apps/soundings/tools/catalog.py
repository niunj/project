"""Build the embedded code and enum tables from the pinned source files."""
import csv,json,sys
from pathlib import Path
import xml.etree.ElementTree as ET
root=Path(sys.argv[1])
def rows(kind):
    data=(root/f"s57{kind}.csv").read_bytes()
    try: text=data.decode('utf8')
    except UnicodeError: text=data.decode('latin1')
    return (r for r in csv.reader(text.splitlines()) if r and r[0].isdigit() and 0<int(r[0])<1000)
old={'features':{},'attributes':{}}
for code,name,alias,*fields in rows('objectclasses'):
    old['features'][code]=dict(name=name,alias=alias,category=fields[3],geometry=fields[4].strip(';').split(';'),attributes=''.join(fields[:3]).strip(';').split(';'))
for code,name,alias,kind,*_ in rows('attributes'):
    old['attributes'][code]=dict(name=name,alias=alias,type=kind)
for code,value,meaning in rows('expectedinput'):
    if code in old['attributes']: old['attributes'][code].setdefault('values',{})[value]=meaning
new={'features':{},'attributes':{},'information':{}}
doc=ET.parse(root/'101_Feature_Catalogue_2.0.0.xml')
for e in doc.iter(): e.tag=e.tag.split('}')[-1]
for typ,key in [('FeatureType','features'),('SimpleAttribute','attributes'),('ComplexAttribute','attributes'),('InformationType','information')]:
    for e in doc.iter('S100_FC_'+typ):
        row=dict(name=e.findtext('name'),alias=e.findtext('alias'),type=e.findtext('valueType') or typ)
        for v in e.iter('listedValue'): row.setdefault('values',{})[v.findtext('code')]=v.findtext('label')
        for v in e.iter('attribute'): row.setdefault('attributes',[]).append(v.get('ref'))
        for v in e.iter('permittedPrimitive'): row.setdefault('geometry',[]).append(v.text)
        new[key][e.findtext('code')]=row
out={'S-57':old,'S-101':new}
for k,v in out.items(): print(k,[(a,len(b)) for a,b in v.items()])
Path('sdk/assets/catalog.json').write_text(json.dumps(out,ensure_ascii=False,separators=(',',':')),encoding='utf8')
