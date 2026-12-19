#!/usr/bin/env python3
"""Bake the Kaikoura understory library and view-independent crown slices."""
from pathlib import Path
import json
import struct
import subprocess
import sys

import numpy as np
from bake_tree_parts import geometry


def part(path,xyz,norm,uv,tri):
    xyz=xyz.copy()
    # Keep the artist's root pivot. A shallow skirt anchors the clump to soil.
    xyz[:,1]/=xyz[:,1].max()
    xyz[:,1]=np.maximum(-.05,xyz[:,1]-.014)
    xyz[:,[0,2]]/=2*np.abs(xyz[:,[0,2]]).max()
    spread=np.linalg.norm(xyz[:,[0,2]],axis=1)
    light=.57+.42*np.clip(.64*xyz[:,1]+.8*spread,0,1)
    norm=norm/np.linalg.norm(norm,axis=1)[:,None]*light[:,None]
    packed=np.rint(np.column_stack((xyz*30000,norm*30000,uv*4096)))
    if not np.all(np.abs(packed)<32768):
        raise ValueError(path)
    with path.open('wb') as stream:
        stream.write(struct.pack('<4sII',b'TR01',len(packed),tri.size))
        packed.astype('<i2').tofile(stream)
        tri.astype('<u4').tofile(stream)


def bake(raw,base,packer,slicer):
    dest=base/'flora'
    dest.mkdir(exist_ok=True)
    path=base/'woodland.json'
    d=json.loads(path.read_text())
    d['nearTrees']=[m for m in d['nearTrees'] if m['profile']!='scrub']
    d['understory']=[]
    for name,role,variants in [('shrub_02','scrub',[0,1,3]),('grass_medium_01','meadow',[0,2,3,4]),
                               ('grass_medium_02','pasture',[0,2]),('fern_02','fern',[2,3]),
                               ('grass_bermuda_01','sward',[0,1,2,3,5,6,7,9,12,14,17,19])]:
        subprocess.run([packer,raw,dest,name],check=True)
        doc=json.loads((raw/(name+'.gltf')).read_text())
        item=dict(profile=role,source='https://polyhaven.com/a/'+name,parts=[])
        for index in variants:
            mesh=doc['meshes'][index]
            assert len(mesh['primitives'])==1
            out=dest/f'{name}-{index}.tree'
            part(out,*geometry(raw/(name+'.bin'),doc,mesh['primitives'][0]))
            item['parts'].append(dict(geometry='flora/'+out.name,map='flora/'+name+'-trunk',foliage=True))
        d['nearTrees' if role=='scrub' else 'understory'].append(item)
    for model in d['nearTrees']:
        kind=model['profile']
        if kind=='scrub':continue
        dest='trees/'+kind+'-layers'
        args=[slicer,base/dest]
        for i,p in enumerate(model['parts']):
            entry=[base/p['geometry'],base/(p['map']+'-color.png'),str(int(p['foliage']))]
            args.extend(entry)
            if kind=='pine' and i in (0,2):
                p['secondary']=True
                args.extend([*entry[:2],entry[2]+'x'])
        subprocess.run(args,check=True)
        model['slices']=[dict(geometry=dest+'.tree',map=dest,foliage=True)]
    path.write_text(json.dumps(d,indent=2,ensure_ascii=False)+'\n')


if __name__=='__main__':
    bake(*map(Path,sys.argv[1:]))
