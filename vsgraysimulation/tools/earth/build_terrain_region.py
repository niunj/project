#!/usr/bin/env python3
"""Publish georeferenced elevation and imagery through the native terrain workflow."""

import argparse
from contextlib import ExitStack
from datetime import datetime
import json
import math
from pathlib import Path
from types import SimpleNamespace
import os
import subprocess
from tempfile import TemporaryDirectory

from PIL import Image
import rasterio

from prepare_coastal_terrain import dump, prepare


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def local_path(root, name):
    return (root / name).resolve(strict=True)


def raster_paths(root, spec):
    paths = [local_path(root, name) for name in spec.get('files', [])]
    for pattern in spec.get('globs', []):
        matches = sorted(root.glob(pattern))
        if not matches:
            raise ValueError(f'No files matched {root / pattern}')
        paths.extend(path.resolve(strict=True) for path in matches)
    if not paths:
        raise ValueError('Each terrain raster input needs files or globs')
    return list(dict.fromkeys(paths))


def prepare_region(config, root, output):
    dem, imagery = config['elevation'], config['imagery']
    if dem['type'] not in ('dtm', 'dsm'):
        raise ValueError('Elevation type must be dtm or dsm')
    coastal = config['water'] == 'coastal'
    if config['water'] not in ('coastal', 'none'):
        raise ValueError('Water must be coastal or none')
    datum = dem['vertical_reference']
    geoid = dem.get('geoid')
    if datum not in ('ellipsoidal', 'orthometric') or (datum == 'orthometric') != bool(geoid):
        raise ValueError('Orthometric elevation requires a geoid grid; ellipsoidal elevation is used directly')
    span, cell = config['span_m'], config['cell_size_m']
    center = config['center_lon_lat']
    dem_step, image_step = dem['spacing_m'], imagery['spacing_m']
    if type(span) is not int or not 100 <= span <= 4000 or not all(
            math.isfinite(x) and x > 0 for x in (cell, dem_step, image_step)):
        raise ValueError('Use a 100–4000 m integral span and positive, finite spacings')
    if len(center) != 2 or not (-180 <= center[0] <= 180 and -90 < center[1] < 90):
        raise ValueError('Expected valid longitude/latitude coordinates')
    bounds = config.get('authoring_bounds_xz_m', [-span/2, -span/2, span/2, span/2])
    west, north, east, south = bounds
    if not (-span/2 <= west < east <= span/2 and -span/2 <= north < south <= span/2):
        raise ValueError('Authoring bounds must be inside the terrain tile extent')
    utc = datetime.fromisoformat(config['utc'].replace('Z', '+00:00'))
    if not utc.tzinfo:
        raise ValueError('Scene UTC requires a timezone')
    geoid_sign = dem.get('geoid_sign', 1.)
    if geoid_sign not in (-1, 1):
        raise ValueError('Geoid sign must be either -1 or 1')
    sea_level = config.get('sea_level_m', 0.)
    water_cut = config.get('water_cut_m')
    if not math.isfinite(sea_level) or (water_cut is not None and not math.isfinite(water_cut)):
        raise ValueError('Water levels must be finite')
    args = SimpleNamespace(center=center, span=span, dem_spacing=dem_step, ortho_spacing=image_step,
                           cell=cell, name=config['name'], utc=utc,
                           provenance=local_path(root, config['source_receipt']),
                           geoid_sign=geoid_sign, sea_level=sea_level, water_cut=water_cut,
                           earth_map=None, out=output)
    with ExitStack() as stack:
        ground = [stack.enter_context(rasterio.open(path)) for path in raster_paths(root, dem)]
        photos = [stack.enter_context(rasterio.open(path)) for path in raster_paths(root, imagery)]
        correction = stack.enter_context(rasterio.open(local_path(root, geoid))) if geoid else None
        prepare(args, ground, photos, correction, coastal=coastal, authoring_bounds=bounds)
    provenance_path = output/'provenance.json'
    provenance = read(provenance_path)
    provenance.update(elevation_type=dem['type'], input_vertical_reference=datum,
                      imagery_acquisition=imagery.get('acquisition'))
    dump(provenance_path, provenance)
    return provenance


def imagery_stream(terrain, output):
    document = read(terrain/'imagery.json')
    for entry in document['assets']:
        source = terrain/entry['path']
        entry['path'] = os.path.relpath(source, output)
        with Image.open(source) as image:
            for tier,edge in (('medium',1024),('detail',2048)):
                if min(image.size)<=edge:
                    continue
                preview=image.copy()
                preview.thumbnail((edge,edge),Image.Resampling.BOX)
                path=output/f'{entry["id"]}-{tier}.png'
                preview.save(path,compress_level=3)
                entry[f'{tier}_path']=path.name
    return document


def publish(exporter, stage, terrain, roam, imagery):
    # All transient archives stay in the staging directory on the same device.
    scene, raw, cap = terrain/'coast.vscene.json', stage/'raw.vxdraw', stage/'cap.vxdraw'
    archive = stage/'terrain.vxdraw'
    for arguments in (('scene', scene, raw), ('terrain-coast-cap', raw, scene, cap),
                      ('terrain-lods', cap, archive)):
        subprocess.run([exporter, *arguments], check=True)
    raw.unlink()
    cap.unlink()
    roam['voxel'] = archive.name
    roam.pop('proxy_voxel', None)
    roam['terrain_imagery_tiers'] = 'terrain-imagery-tiers.json'
    dump(stage/roam['terrain_imagery_tiers'], imagery)
    dump(stage/'roam.json', roam)


def publish_models(exporter, stage, terrain, roam, manifests):
    from cook_coastal_model_shards import cook

    cook(terrain/'coast.vscene.json', stage, manifests, None, 250., False)
    sectors = read(stage/'model-sectors.json')['sectors']
    overlays = []
    for sector in sectors:
        archive = stage/sector['archive']
        subprocess.run([exporter, 'scene', stage/sector['scene'], archive], check=True)
        if 'display' in sector:
            overlay = archive.with_suffix('.display.vxdraw')
            subprocess.run([exporter, 'append-display', archive, stage/sector['display'], overlay], check=True)
        else:
            overlay = archive
        overlays.append(overlay)
    if overlays:
        # The editable sector scenes remain available alongside the native
        # view. Loading a render bake does not substitute it for simulation.
        archive = stage/'with-models.vxdraw'
        subprocess.run([exporter, 'assemble-overlays', archive, stage/roam['voxel'], *overlays], check=True)
        roam['voxel'] = archive.name
        if (stage/'new-foliage.bindings').exists():
            roam['foliage_bindings'] = 'new-foliage.bindings'
        dump(stage/'roam.json', roam)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('region', type=Path)
    parser.add_argument('--data-root', type=Path)
    parser.add_argument('--earth-map', type=Path)
    parser.add_argument('--model-manifest', type=Path, action='append', default=[],
                        help='Prepared building or vegetation instances in the region chart')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--exporter', type=Path, default=Path('build/vsgraysim_native_export'))
    args = parser.parse_args()
    region = args.region.resolve(strict=True)
    output = args.out.resolve()
    if output.exists():
        parser.error('Choose a new output directory')
    config = read(region)
    if config.get('format') != 'vsgraysim-terrain-region-v1':
        parser.error('Expected a vsgraysim-terrain-region-v1 recipe')
    root = args.data_root.resolve(strict=True) if args.data_root else region.parent
    output.parent.mkdir(parents=True, exist_ok=True)
    exporter = args.exporter.resolve(strict=True)
    earth_map = args.earth_map.resolve(strict=True) if args.earth_map else None
    with TemporaryDirectory(prefix=f'.{output.name}-', dir=output.parent) as temporary:
        stage = Path(temporary)/'publish'
        terrain = stage/'terrain'
        provenance = prepare_region(config, root, terrain)
        roam = read(terrain/'roam.json')
        if earth_map:
            roam['earth_map'] = os.path.relpath(earth_map, output)
            roam['earth_patch_blend_m'] = max(100., provenance['elevation_source_m']*3)
        imagery = imagery_stream(terrain, stage)
        publish(exporter, stage, terrain, roam, imagery)
        if args.model_manifest:
            publish_models(exporter, stage, terrain, roam,
                           [path.resolve(strict=True) for path in args.model_manifest])
        dump(stage/'region.json', {'format': config['format'], 'name': config['name'],
             'terrain': 'terrain/coast.vscene.json', 'roam': 'roam.json',
             'provenance': 'terrain/provenance.json', 'anchor': provenance['anchor'],
             'authoring_bounds_xz_m': provenance['authoring_bounds_xz_m'],
             'elevation_valid_fraction': provenance['valid_elevation_fraction'],
             'detail_layers': {'ground_materials': 'default',
                               'model_sectors': 'model-sectors.json' if args.model_manifest else None}})
        stage.rename(output)


if __name__ == '__main__':
    main()
