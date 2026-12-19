#!/usr/bin/env python3
"""Separate the physical antenna mesh for CG-57 display animation."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


def read_node(lines, start):
    end = start + 1
    while not lines[end].startswith('kids '):
        end += 1
    children = []
    cursor = end + 1
    for _ in range(int(lines[end].split()[1])):
        child, cursor = read_node(lines, cursor)
        children.append(child)
    return (lines[start:end], children), cursor


def partition(node):
    attrs, children = node
    if 'name "SPS-49-Antenna"' in attrs:
        return None, node
    pairs = [partition(child) for child in children]
    hull = (attrs, [body for body, _ in pairs if body is not None])
    isolated = [aerial for _, aerial in pairs if aerial is not None]
    return hull, ((attrs, isolated) if isolated else None)


def write_node(stream, node):
    attrs, children = node
    stream.write('\n'.join(attrs) + f'\nkids {len(children)}\n')
    for child in children:
        write_node(stream, child)


def split_source(source, output):
    lines = (source/'CG-57.ac').read_text(encoding='ascii').splitlines()
    start = lines.index('OBJECT world')
    model, _ = read_node(lines, start)
    hull, antenna = partition(model)
    if antenna is None:
        raise ValueError('named CG-57 antenna not present in the bundled asset')
    output.mkdir(parents=True, exist_ok=True)
    for name, node in (('hull', hull), ('antenna', antenna)):
        with (output/f'{name}.ac').open('w', encoding='ascii') as stream:
            stream.write('\n'.join(lines[:start])+'\n')
            write_node(stream, node)
    for texture in source.glob('*.png'):
        shutil.copy2(texture, output/texture.name)


def prepare_voxel_rig(source, output, osgconv):
    """Keep both meshes in the published vessel frame and rebase the antenna at its pivot."""
    with tempfile.TemporaryDirectory() as stage:
        stage = Path(stage)
        split_source(source, stage)
        meshes = {}
        for name in ('hull', 'antenna'):
            subprocess.run([osgconv, '-O', 'noRotation', str(stage/f'{name}.ac'),
                            str(stage/f'{name}.obj')], check=True)
            meshes[name] = (stage/f'{name}.obj').read_text().splitlines()
        hull = [tuple(map(float, line.split()[1:])) for line in meshes['hull'] if line.startswith('v ')]
        xs, _, zs = zip(*hull)
        centre_x = (min(xs)+max(xs))/2
        centre_z = (min(zs)+max(zs))/2
        # CG-57.xml names the pivot in the FlightGear X-forward, Z-up frame.
        pivot_x, pivot_y = 29.6884, 27.6858
        output.mkdir(parents=True, exist_ok=True)
        for name, lines in meshes.items():
            shift = (-centre_z, 0., centre_x) if name == 'hull' else (0., -pivot_y, pivot_x)
            with (output/f'{name}.obj').open('w') as mesh:
                for line in lines:
                    field = line.split(maxsplit=1)
                    if field and field[0] in ('v','vn'):
                        x,y,z = map(float, field[1].split())
                        dx,dy,dz = shift if field[0]=='v' else (0.,0.,0.)
                        line = f'{field[0]} {z+dx:.9g} {y+dy:.9g} {-x+dz:.9g}'
                    elif field and field[0] in ('g','o'):
                        line = line.replace(str(stage)+'/', '')
                    mesh.write(line+'\n')
            with (output/f'{name}.mtl').open('w') as material:
                for line in (stage/f'{name}.mtl').read_text().splitlines():
                    field = line.split(maxsplit=1)
                    if field and field[0]=='map_Kd':
                        line = f'map_Kd ../source/{Path(field[1]).name}'
                    material.write(line+'\n')
        print(f'CG-57 source pivot in hull coordinates: (0, {pivot_y}, {centre_x-pivot_x:.6f})')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--voxel-rig', action='store_true')
    parser.add_argument('--osgconv', default='osgconv')
    args = parser.parse_args()
    source = Path(__file__).resolve().parents[2] / 'models' / 'CG-57' / 'source'
    if args.voxel_rig:
        prepare_voxel_rig(source, args.output, args.osgconv)
    else:
        split_source(source, args.output)


if __name__ == '__main__':
    main()
