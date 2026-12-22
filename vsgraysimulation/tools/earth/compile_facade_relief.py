"""Compile generated wall charts to a display-only, metre-space relief recipe.

Input is the paired-triangle wall layout emitted by kaikoura_facade, not
arbitrary OBJ. The wall chart and all inferred openings stay in the same
local frame as the original shell. No simulation data is rewritten.
"""
import argparse
import json
import math
import os
from pathlib import Path

import numpy as np
from PIL import Image


def runs(mask, gap):
    values = np.flatnonzero(mask)
    if values.size:
        for group in np.split(values, np.where(np.diff(values) > gap + 1)[0] + 1):
            yield int(group[0]), int(group[-1])


def openings(image, span, top, u0, u1, v0, dv):
    # Only accept the generated glass ramp and door fill. Dark roof,
    # foundation and shadow texels are not evidence for an opening.
    h, w, _ = image.shape
    x0, x1 = round(w*u0-.5), round(w*u1-.5)
    base = round(h*v0-.5)
    sy = -dv*h
    if x1 <= x0 or sy <= 0:
        return []
    sx = (x1-x0)/span
    start = max(0, base-round(top*sy))
    crop = image[start:base+1, x0:x1+1]
    # Atlas revisions use both five- and six-step ramps. Test chroma,
    # not absolute brightness, to retain the shaded end of either ramp.
    r,g,b = crop.astype(np.int16).transpose(2,0,1)
    glass = (r < 82) & (g-r >= 14) & (g-r <= 23) & (b-g >= 6) & (b-g <= 19)
    door = (crop == [78,88,84]).all(axis=2)
    slats = (crop == [95,101,99]).all(axis=2)
    mask = glass | slats | door | (crop == [86,106,115]).all(axis=2)
    result = []
    for left,right in runs(mask.sum(axis=0) >= 3, max(1, round(.21*sx))):
        rows = mask[:, left:right+1].sum(axis=1)
        active = np.flatnonzero(rows > 1)
        if len(active) < 4:
            continue
        entry = bool(door[:, left:right+1].sum() > .15*sx*sy)
        margin = .10 if not entry else .085
        a, b = left/sx-margin, right/sx+margin
        y = (base-start-active[-1])/sy-margin
        z = (base-start-active[0])/sy+(.16 if not entry else .14)
        if .62 < b-a < 2.45 and .56 < z-y < 2.4 and a > .08 and b < span-.08:
            result.append([round(float(k),4) for k in (a,b,y,z)]+[entry])
    return result


def roof_folds(triangle, normal, pitch=.61):
    """Clip suggested sheet joints against each pitched face in object space.
    Adjacent triangles share the same metre grid, including across ridges.
    """
    if not .46 < normal[1] < .998:
        return
    axis = np.array([normal[2], 0., -normal[0]])
    axis /= np.linalg.norm(axis)
    if axis[np.argmax(np.abs(axis))] < 0:
        axis *= -1
    projection = triangle @ axis
    low, high = projection.min(), projection.max()
    if high-low > 750 or not np.isfinite(projection).all():
        raise ValueError("invalid roof extent")
    for i in range(math.ceil(low/pitch-.5), math.ceil(high/pitch-.5)):
        cut = (i+.5)*pitch
        hits = []
        for k, u in enumerate(projection):
            v = projection[k-1]
            if min(u,v) <= cut < max(u,v):
                hits.append(triangle[k]+(triangle[k-1]-triangle[k])*((cut-u)/(v-u)))
        if len(hits)==2 and np.linalg.norm(hits[1]-hits[0])>.075:
            yield [p.round(5).tolist() for p in hits]


def roof_caps(obj, folds=None):
    """Recover actual creases between roof planes. Skip triangulation
    diagonals, open boundaries and non-manifold edges. Cap width is inferred.
    """
    vertices, adjacent = [], {}
    roof = False
    for line in obj.read_text().splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == 'v':
            vertices.append(np.asarray(fields[1:4], dtype=float))
        elif fields[0] == 'usemtl':
            roof = fields[1] == 'roof'
        elif roof and fields[0] == 'f' and len(fields) == 4:
            ids = [int(x.split('/')[0])-1 for x in fields[1:]]
            if any(i < 0 or i >= len(vertices) for i in ids):
                raise ValueError(f'invalid roof index in {obj}')
            a, b, c = (vertices[i] for i in ids)
            normal = np.cross(b-a, c-a)
            if abs(normal[1]) < 1e-6:
                continue
            normal *= np.sign(normal[1])/np.linalg.norm(normal)
            if folds is not None:
                folds.extend(roof_folds(np.array([a,b,c]), normal))
            for x, y, opposite in zip(ids, ids[1:]+ids[:1], ids[2:]+ids[:2]):
                adjacent.setdefault(tuple(sorted((x, y))), []).append((normal, vertices[opposite]))
    caps = []
    for (i,j), faces in adjacent.items():
        if len(faces) != 2 or np.dot(faces[0][0],faces[1][0]) >= math.cos(math.radians(9)):
            continue
        a, b = vertices[i], vertices[j]
        if np.linalg.norm((b-a)[[0,2]]) < .55 or min(a[1],b[1]) < .1:
            continue
        # Store the actual signed slopes on both sides of the crease.
        side = np.array([a[2]-b[2],0.,b[0]-a[0]])
        side /= np.linalg.norm(side)
        sides = sorted((np.dot(q-a,side), -np.dot(side,n)/n[1]) for n,q in faces)
        if not sides[0][0] < 0 < sides[1][0]:
            continue
        slopes = [k[1] for k in sides]
        if max(map(abs,slopes)) > 2:
            continue
        # The facet containing points on +side has its normal facing
        # +side on convex ribs, -side in valleys. Use the third vertex.
        caps.append([a.tolist(), b.tolist(), [round(v,6) for v in slopes]])
    return caps


def compile_shell(obj):
    points, uv, triangles = [], [], []
    active = False
    for line in obj.read_text().splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == 'v':
            points.append(list(map(float, fields[1:4])))
        elif fields[0] == 'vt':
            uv.append([float(fields[1]), 1.-float(fields[2])])
        elif fields[0] == 'usemtl':
            active = fields[1] == 'facade'
        elif active and fields[0] == 'f':
            triangles.append([(points[int(x)-1], uv[int(t)-1]) for x,t in
                              (token.split('/')[:2] for token in fields[1:])])
    atlas = obj.with_name(obj.stem+'-facade.png')
    if not triangles or not atlas.exists():
        return []
    image = np.asarray(Image.open(atlas).convert('RGB'))
    walls = []
    for f,g in zip(triangles[::2],triangles[1::2],strict=True):
        if len(f)!=3 or len(g)!=3 or f[0]!=g[0] or f[2]!=g[1]:
            raise ValueError(f'unsupported facade chart in {obj}')
        (b,ub),(a,ua),(_,floor) = f
        span = math.hypot(b[0]-a[0],b[2]-a[2])
        if span < .10 or min(a[1],b[1]) < .1:
            continue
        v0 = floor[1]
        dv = (ua[1]-v0)/a[1]
        bounds = [ua[0],ub[0],v0,dv]
        if not 0 <= ua[0] < ub[0] <= 1 or dv >= 0:
            continue
        walls.append([a,b,[round(x,8) for x in bounds],
                      openings(image,span,max(a[1],b[1]),*bounds)])
    return walls


def window_components(source, destination):
    """Extract only the two reusable opaque casements of the local CC0 kit.

    Preserve original UVs and normals. Normalise dimensions via instance pose
    at draw time. The glass and the opening still come from the survey chart.
    """
    doc = json.loads(source.read_text())
    buf = (source.parent/doc['buffers'][0]['uri']).read_bytes()

    def read(index, kind):
        a = doc['accessors'][index]
        view = doc['bufferViews'][a['bufferView']]
        if a['type'] != kind or view['buffer'] != 0 or 'sparse' in a:
            raise ValueError("unexpected facade vertex layout")
        width = {'VEC2':2, 'VEC3':3, 'SCALAR':1}[kind]
        dtype = np.dtype({5126:'<f4',5123:'<u2',5125:'<u4'}[a['componentType']])
        offset = a.get('byteOffset',0)
        stride = view.get('byteStride', width*dtype.itemsize)
        if offset+(a['count']-1)*stride+width*dtype.itemsize > view['byteLength']:
            raise ValueError("truncated component chart")
        return np.ndarray((a['count'],width),dtype,buf,view.get('byteOffset',0)+offset,
                          strides=(stride,dtype.itemsize))

    def component(name, material):
        node = next(n for n in doc['nodes'] if n['name']==name)
        pieces = doc['meshes'][node['mesh']]['primitives']
        part = next(x for x in pieces if doc['materials'][x['material']]['name'].endswith('_'+material))
        attrib = part['attributes']
        vertices = np.column_stack([read(attrib['POSITION'],'VEC3'), read(attrib['NORMAL'],'VEC3'),
                                    read(attrib['TEXCOORD_0'],'VEC2')])
        indices = read(part['indices'],'SCALAR').ravel()
        if not np.isfinite(vertices).all() or len(indices)%3 or indices.max()>=len(vertices):
            raise ValueError(f'invalid casement {name}')
        return dict(name=name, vertices=vertices.astype(float).round(7).tolist(), indices=indices.tolist())

    frames = [component(f'window_centered_{size}_03', 'objects') for size in ('small', 'large')]
    charts = {k:source.parent/'textures'/f'modular_urban_apartments_facade_objects_{suffix}_2k.jpg'
              for k,suffix in [('color','diff'), ('normal','nor_gl'), ('orm','arm')]}
    if not all(p.is_file() for p in charts.values()):
        return None
    trim = {k:Path(str(v).replace('_objects_', '_trim_01_')) for k,v in charts.items()}
    fittings = {}
    if all(p.is_file() for p in trim.values()):
        fittings = dict(
            door=component('door_centered_small_02','objects'),
            alternates=[component(name,'objects') for name in ('door_centered_small_01','door_offset_small_02')],
            cornice=component('cornice_standard_standard_01','trim_01'),
            base=component('dado_standard_standard_01','trim_01'),
            maps={k:os.path.relpath(v,destination) for k,v in trim.items()})
    return dict(frames=frames, fittings=fittings, maps={k:os.path.relpath(v,destination) for k,v in charts.items()},
                source='Poly Haven / James Ray Cock / Modular Urban Apartments Facade / CC0')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scene', type=Path)
    parser.add_argument('manifest', type=Path)
    args = parser.parse_args()
    manifest = json.loads(args.manifest.read_text())
    # Optional, co-registered survey classifications. Do not transfer a
    # building type between different anchors/revisions of the same region.
    index_path = args.scene.parent / 'buildings/models.json'
    index = json.loads(index_path.read_text()) if index_path.is_file() else {}
    profiles = {o['id']:o for o in index.get('objects', [])} if index.get('anchor') == manifest['anchor'] else {}
    shells = []
    for entry in json.loads(args.scene.read_text())['objects']:
        if entry['role'] != 'structure' or not entry['id'].startswith('building-'):
            continue
        obj = args.scene.parent / entry['source']['path']
        if obj.suffix != '.obj' or not obj.with_name(obj.stem+'-facade.png').exists():
            continue
        walls = compile_shell(obj)
        if walls:
            folds = []
            caps = roof_caps(obj, folds)
            # Inferred cladding, not a measured material identification.
            roof = obj.with_name(obj.stem+'-roof.png')
            tint = [.22, .22, .22]
            if folds and roof.is_file():
                with Image.open(roof) as image:
                    rgb = np.asarray(image.convert("RGB").resize((1,1), Image.Resampling.BOX))[0,0]/255.
                    tint = np.where(rgb<=.04045,rgb/12.92,((rgb+.055)/1.055)**2.4).round(5).tolist()
            with Image.open(obj.with_name(obj.stem+'-facade.png')) as image:
                sample = np.asarray(image.convert("RGB").resize((32,32), Image.Resampling.BOX))/255.
                mean = np.mean(np.where(sample<=.04045,sample/12.92,((sample+.055)/1.055)**2.4),axis=(0,1))
            profile = profiles.get(entry['id'], {})
            lining = (profile.get('facade', {}).get('treatment', '')
                      if profile.get('position_m') == entry['position_m'] else '')
            shells.append(dict(cladding=lining, wall_tint=mean.round(5).tolist(), id=entry['id'], position=entry['position_m'], walls=walls, roof_caps=caps,
                               roof_folds=folds, roof_tint=tint,
                               atlas=os.path.relpath(obj.with_name(obj.stem+'-facade.png'),args.manifest.parent)))
    recipe = dict(format='inferred-facade-v1', anchor=manifest['anchor'], shells=shells)
    base = Path(__file__).resolve().parents[2]/'models/Environment/ModularUrbanApartments/textures'
    maps = {key:base/f'modular_urban_apartments_facade_plaster_{suffix}_2k.jpg'
            for key,suffix in [('normal','nor_gl'),('orm','arm')]}
    if all(p.is_file() for p in maps.values()):
        recipe['wall_pbr'] = {k:os.path.relpath(p,args.manifest.parent) for k,p in maps.items()}
    kit = base.parent/'modular_urban_apartments_facade_2k.gltf'
    if kit.is_file() and (base.parent/'modular_urban_apartments_facade.bin').is_file():
        windows = window_components(kit,args.manifest.parent)
        if windows:
            recipe['window_kit'] = windows
    output = args.manifest.with_name('facade-relief.json')
    output.write_text(json.dumps(recipe,separators=(',',':')))
    manifest['facade_relief'] = output.name
    args.manifest.write_text(json.dumps(manifest, ensure_ascii=False,indent=2)+'\n')
    print(len(shells),'shells',sum(len(w[3]) for s in shells for w in s['walls']),'inferred openings')


if __name__ == '__main__':
    main()
