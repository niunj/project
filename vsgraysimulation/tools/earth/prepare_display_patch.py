#!/usr/bin/env python3
"""Carve a surveyed or authored street footprint out of a textured city display archive's sources."""

import argparse
import json
import math
import os
from collections import defaultdict
from pathlib import Path

from prepare_hongkong_oblique import nonzero_triangle


def read_obj(path):
    points, uv, triangles = [], [], []
    material = library = None
    with path.open() as stream:
        for line in stream:
            columns = line.split()
            if not columns:
                continue
            kind, *values = columns
            if kind == 'v':
                points.append(tuple(map(float, values[:3])))
            elif kind == 'vt':
                uv.append(tuple(map(float, values[:2])))
            elif kind == 'mtllib':
                if library is not None:
                    raise ValueError(f'{path} has multiple material libraries')
                library = path.parent / ' '.join(values)
            elif kind == 'usemtl':
                material = ' '.join(values)
            elif kind == 'f':
                if material is None or len(values) != 3:
                    raise ValueError(f'{path} must use textured triangles')
                corners = [corner.split('/')[:2] for corner in values]
                triangles.append((material, tuple((*points[int(p)-1], *uv[int(t)-1]) for p, t in corners)))
    if not library or not triangles:
        raise ValueError(f'{path} has no textured triangles')
    return triangles, library


def cutout(entry):
    ring = tuple(tuple(map(float, point)) for point in entry['polygon_xz_m'])
    if len(ring) < 3 or any(len(point) != 2 or not all(map(math.isfinite, point)) for point in ring):
        raise ValueError('a cutout needs at least three finite x/z vertices')
    edges = tuple(zip(ring, ring[1:] + ring[:1]))
    signed_area = sum(ax*bz-bx*az for (ax, az), (bx, bz) in edges)
    if abs(signed_area) < 1.e-8:
        raise ValueError('cutout has no area')
    sign = 1 if signed_area > 0 else -1
    planes = []
    min_y = entry.get('min_y_m')
    max_y = entry.get('max_y_m')
    if min_y is not None:
        if not math.isfinite(min_y) or (max_y is not None and min_y >= max_y):
            raise ValueError('cutout has an invalid minimum y')
        planes.append((0., 1., 0., -min_y))
    if max_y is not None:
        if not math.isfinite(max_y):
            raise ValueError('cutout maximum y must be finite')
        planes.append((0., -1., 0., max_y))
    for (ax, az), (bx, bz) in edges:
        dx, dz = bx-ax, bz-az
        if math.hypot(dx, dz) < 1.e-8:
            raise ValueError('cutout contains a repeated vertex')
        plane = (-sign*dz, 0., sign*dx, sign*(dz*ax-dx*az))
        if any(distance((x, 0., z), plane) < -1.e-7 for x, z in ring):
            raise ValueError('a cutout must be convex')
        planes.append(plane)
    x, z = zip(*ring)
    return (min(x), min(z), max(x), max(z)), tuple(planes)


def distance(point, plane):
    x, y, z = point[:3]
    nx, ny, nz, offset = plane
    return nx*x + ny*y + nz*z + offset


def split(polygon, plane):
    positive, negative = [], []
    previous = polygon[-1]
    before = distance(previous, plane)
    for current in polygon:
        after = distance(current, plane)
        if (before < 0 < after) or (after < 0 < before):
            weight = before / (before-after)
            vertex = tuple(a+(b-a)*weight for a, b in zip(previous, current))
            positive.append(vertex)
            negative.append(vertex)
        if after >= 0:
            positive.append(current)
        if after <= 0:
            negative.append(current)
        previous, before = current, after
    return positive, negative


def triangulate(polygon):
    triangles = []
    for i in range(1, len(polygon)-1):
        triangle = (polygon[0], polygon[i], polygon[i+1])
        if nonzero_triangle([point[:3] for point in triangle]):
            triangles.append(triangle)
    return triangles


def subtract(triangle, planes):
    outside = []
    inside = triangle
    for plane in planes:
        distances = [distance(point, plane) for point in inside]
        if min(distances) >= 0:
            continue
        if max(distances) <= 0:
            return [triangle], False
        inside, piece = split(inside, plane)
        outside.extend(triangulate(piece))
    return (outside, True) if triangulate(inside) else ([triangle], False)


def triangle_bounds(triangle):
    x, _, z, *_ = zip(*triangle)
    return min(x), min(z), max(x), max(z)


def overlaps(a, b):
    return a[0] <= b[2] and a[2] >= b[0] and a[1] <= b[3] and a[3] >= b[1]


def write_obj(path, surfaces, library):
    path.parent.mkdir(parents=True)
    points, uv, faces = {}, {}, defaultdict(list)
    for material, triangle in surfaces:
        faces[material].append([(points.setdefault(p[:3], len(points)+1), uv.setdefault(p[3:], len(uv)+1))
                                for p in triangle])
    with library.open() as source, path.with_suffix('.mtl').open('w') as output:
        for line in source:
            fields = line.split(maxsplit=1)
            if fields and fields[0] == 'map_Kd':
                image = (library.parent / fields[1].strip()).resolve(strict=True)
                line = f'map_Kd {os.path.relpath(image, path.parent)}\n'
            output.write(line)
    with path.open('w') as output:
        output.write(f'mtllib {path.with_suffix(".mtl").name}\n')
        for point in points:
            output.write('v %.8f %.8f %.8f\n' % point)
        for point in uv:
            output.write('vt %.10f %.10f\n' % point)
        for material, polygons in faces.items():
            output.write(f'usemtl {material}\n')
            for face in polygons:
                output.write('f ' + ' '.join(f'{p}/{t}' for p, t in face) + '\n')


def prepare(photo, output, layers):
    photo = photo.resolve(strict=True)
    source = json.loads(photo.read_text())
    output = output.resolve()
    cutouts, replacements, identifiers = [], [], set()
    for assets, integration in layers:
        assets = assets.resolve(strict=True)
        generated = json.loads(assets.read_text())
        if 'anchor' in generated and source['anchor'] != generated['anchor']:
            raise ValueError('display assets and photogrammetry do not share an anchor')
        cutouts.extend(cutout(entry) for entry in json.loads(integration.read_text())['cutouts'])
        for asset in generated['assets']:
            if asset['id'] in identifiers:
                raise ValueError(f'duplicate replacement asset {asset["id"]}')
            identifiers.add(asset['id'])
            path = (assets.parent / asset['path']).resolve(strict=True)
            replacements.append(dict(asset, path=os.path.relpath(path, output)))
    if not cutouts or not replacements:
        raise ValueError('display patch requires cutouts and replacement assets')
    output.mkdir(parents=True, exist_ok=False)
    touched, retained = [], []
    for asset in source['assets']:
        object_id = asset['id']
        if Path(object_id).name != object_id or object_id in ('', '..', '.'):
            raise ValueError(f'invalid archive object id: {object_id}')
        path = (photo.parent / asset['path']).resolve(strict=True)
        triangles, library = read_obj(path)
        result, carved = [], 0
        for material, triangle in triangles:
            pieces = [triangle]
            removed = False
            bounds = triangle_bounds(triangle)
            for region, planes in cutouts:
                if not overlaps(region, bounds):
                    continue
                next_pieces = []
                for piece in pieces:
                    outside, cut = subtract(piece, planes)
                    removed |= cut
                    next_pieces.extend(outside)
                pieces = next_pieces
            carved += removed
            result.extend((material, piece) for piece in pieces)
        if not carved:
            continue
        touched.append({'id': object_id, 'input_faces': len(triangles), 'carved_faces': carved,
                        'remaining_faces': len(result)})
        if result:
            out_object = output / object_id / 'crop.obj'
            write_obj(out_object, result, library)
            retained.append(dict(asset, path=str(out_object.relative_to(output))))

    if not touched:
        raise ValueError('replacement footprint did not touch the photogrammetry surfaces')
    patch = {key: source[key] for key in ('format', 'anchor', 'bounds_xz_m')}
    patch['assets'] = retained + replacements
    manifest = {'format': 'vsgraysim-display-replacement-v1', 'replace': [entry['id'] for entry in touched],
                'reference': [asset['id'] for asset in replacements]}
    generated = {'anchor': source['anchor'], 'assets': replacements}
    for name, value in [('patch.json', patch), ('replacement.json', manifest), ('carved.json', touched),
                        ('generated-assets.json', generated)]:
        (output / name).write_text(json.dumps(value, indent=2, allow_nan=False) + '\n')
    print(f'Carved {len(touched)} source sectors, retained {len(retained)} partial sectors, inserted {len(replacements)} assets')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('photo_manifest', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--layer', nargs=2, action='append', required=True, type=Path,
                        metavar=('ASSETS', 'INTEGRATION'))
    args = parser.parse_args()
    prepare(args.photo_manifest, args.output, args.layer)
