#!/usr/bin/env python3
"""Publish reusable material and vegetation layers for a built terrain region."""

import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from build_terrain_region import read
from prepare_coastal_terrain import dump
from terrain_region_detail import grass_tiles, terrain_layers


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('region', type=Path, help='Output directory from build_terrain_region.py')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--retain-roam', type=Path, help='Existing approved same-chart scene with built features')
    parser.add_argument('--roads', type=Path, help='Prepared pavement masks or GeoJSON pavement polygons')
    parser.add_argument('--footprints', type=Path, help='WGS84 GeoJSON building mask')
    parser.add_argument('--cover', type=Path, help='GeoTIFF ground cover classes: 0–4, nodata 255')
    parser.add_argument('--vegetation', type=Path, help='JSON grass placement parameters')
    parser.add_argument('--replace-grass', type=Path, help='Display manifest of old grass patches in the retained archive')
    parser.add_argument('--exporter', type=Path, default=Path('build/vsgraysim_native_export'))
    args = parser.parse_args()
    output = args.out.resolve()
    if output.exists():
        parser.error('Choose a new output directory')
    if args.replace_grass and not (args.retain_roam and args.vegetation):
        parser.error('Replacing grass requires a retained view and a grass profile')
    region = args.region.resolve(strict=True)
    receipt = read(region/'region.json')
    terrain = (region/receipt['terrain']).parent
    provenance = read(region/receipt['provenance'])
    roam_path = args.retain_roam.resolve(strict=True) if args.retain_roam else region/receipt['roam']
    roam = read(roam_path)
    archive = (roam_path.parent/roam['voxel']).resolve(strict=True)
    if roam['bounds_xz_m'] != provenance['bounds_xz_m']:
        parser.error('The retained view and prepared terrain have different bounds')
    imagery_path = (roam_path.parent/roam['terrain_imagery_tiers']).resolve(strict=True)
    imagery = read(imagery_path)
    if imagery['anchor'] != provenance['anchor']:
        parser.error('The retained archive and prepared terrain have different anchors')
    for entry in imagery['assets']:
        for key in ('path', 'medium_path', 'detail_path'):
            if key in entry:
                entry[key] = os.path.relpath((imagery_path.parent/entry[key]).resolve(strict=True), output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=f'.{output.name}-', dir=output.parent) as temporary:
        stage = Path(temporary)
        labels, transform, material = terrain_layers(terrain, imagery, provenance, stage/'ground',
                                                     args.roads, args.footprints, args.cover)
        for key in ('earth_map', 'object_overlay', 'foliage_bindings', 'voxel', 'proxy_voxel'):
            if key in roam:
                roam[key] = os.path.relpath((roam_path.parent/roam[key]).resolve(strict=True), output)
        vegetation = {'status': 'existing scene only', 'tufts': 0, 'display_patches': 0}
        if args.vegetation:
            entries, count = grass_tiles(terrain, stage/'grass', labels, transform,
                                         provenance['authoring_bounds_xz_m'], provenance, read(args.vegetation))
            if entries:
                manifest = {'format': 'vsgraysim-display-assets-v1', 'anchor': provenance['anchor'], 'assets': entries}
                if args.replace_grass:
                    old = read(args.replace_grass)
                    if old['anchor'] != provenance['anchor']:
                        raise ValueError('Old grass patches are from another chart')
                    manifest['remove_display'] = [entry['id'] for entry in old['assets']]
                dump(stage/'grass-display.json', manifest)
                subprocess.run([args.exporter.resolve(strict=True), 'append-display',
                                archive, stage/'grass-display.json', stage/'refined.vxdraw'], check=True)
                roam['voxel'] = 'refined.vxdraw'
                roam.pop('proxy_voxel', None)
                vegetation = {'status': 'inferred ground cover with two display LODs',
                              'tufts': count, 'display_patches': len(entries)}
            else:
                vegetation['status'] = ('imagery too coarse for grass placement'
                                         if provenance['ortho_source_m'] > 1. else 'no eligible vegetation')
        roam['terrain_imagery_tiers'] = 'terrain-imagery-tiers.json'
        dump(stage/roam['terrain_imagery_tiers'], imagery)
        dump(stage/'roam.json', roam)
        dump(stage/'refinement.json', {'region': receipt['name'], 'anchor': provenance['anchor'],
             'authoring_bounds_xz_m': provenance['authoring_bounds_xz_m'], 'ground': material,
             'vegetation': vegetation, 'uses_existing_foliage_wind': 'foliage_bindings' in roam})
        stage.rename(output)


if __name__ == '__main__':
    main()
