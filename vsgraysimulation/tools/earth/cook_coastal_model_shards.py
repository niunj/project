#!/usr/bin/env python3
"""Prepare spatially grouped editable scenes for baking one coastal model overlay."""

import argparse
from collections import defaultdict
import math
from pathlib import Path

from cook_coastal_detail import model_objects, read, relative, write


def cook(coast, output, manifests, retained, tile_size, coarse_buildings):
    coast = read(coast)
    anchor = [coast['geo_anchor'][key] for key in ('lat','lon','alt','heading_deg')]
    existing = {obj['id'] for obj in read(retained)['objects']} if retained else set()
    objects = {}
    groups = defaultdict(list)
    output.mkdir(parents=True, exist_ok=True)
    for path in manifests:
        contents = read(path)
        if contents.get('anchor', contents.get('geo_anchor')) != anchor:
            raise ValueError(f'Model source uses a different coastal anchor: {path}')
        for item in contents['objects']:
            if item['id'] in existing:
                continue
            if item['id'] in objects:
                raise ValueError(f'Duplicate new object {item["id"]}')
            record = dict(item)
            for key in ('obj', 'display_obj', 'display_lod_obj'):
                if key in record:
                    record[key] = str((path.parent/record[key]).resolve(strict=True))
            if coarse_buildings and 'building_id' in record:
                record['fine_surface'] = False
            x, _, z = record['position_m']
            groups[(math.floor(x/tile_size), math.floor(z/tile_size))].append(record)
            objects[record['id']] = record

    folder = output/'sectors'
    folder.mkdir(exist_ok=True)
    template = {name:coast[name] for name in ('format','fixed_step_seconds','geo_anchor','utc_origin','loading')}
    template['weather'] = {'initial':{'preset':'clear','wind_speed_mps':0.}}
    sectors, bindings = [], []
    for (x,z), records in sorted(groups.items()):
        for start in range(0,len(records),192):
            name = f'sector-x{x:+d}-z{z:+d}-{start//192}'
            manifest = folder/f'{name}.models.json'
            for record in records:
                for key in ('obj', 'display_obj', 'display_lod_obj'):
                    if key in record:
                        record[key] = relative(Path(record[key]), folder)
            write(manifest, {'anchor':anchor, 'objects':records})
            instances, winds, display = model_objects([manifest],folder)
            scene = folder/f'{name}.vscene.json'
            write(scene, dict(template, objects=instances))
            entry = {'scene': relative(scene,output), 'archive':f'sectors/{name}.vxdraw',
                     'instances':len(instances)}
            if display:
                details = folder/f'{name}.display.json'
                write(details, {'format':'vsgraysim-display-assets-v1',
                    'anchor':anchor,'assets':display})
                entry['display'] = relative(details,output)
            sectors.append(entry)
            bindings.extend(winds)
    if bindings:
        (output/'new-foliage.bindings').write_text('native-foliage-bindings-v1\n'+'\n'.join(bindings)+'\n',
                                                  encoding='utf-8')
    write(output/'model-sectors.json', {'format':'coastal-model-sectors-v1',
        'anchor':anchor, 'sector_size_m':tile_size,
        'sources':[relative(path.resolve(),output) for path in manifests],
        'retained_instances':len(existing), 'additional_instances':len(objects), 'sectors':sectors})
    print(f'{len(objects)} additional model parts in {len(sectors)} editable sectors')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--coast', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--models', nargs='+', required=True, type=Path)
    parser.add_argument('--retain', type=Path)
    parser.add_argument('--tile-m', type=float, default=250.)
    parser.add_argument('--compact-building-display', action='store_true')
    args = parser.parse_args()
    if not math.isfinite(args.tile_m) or args.tile_m<=0.:
        parser.error('Sector size must be finite and positive')
    cook(args.coast, args.out, args.models, args.retain, args.tile_m, args.compact_building_display)
