#!/usr/bin/env python3
"""Publish measured orthophoto context around a local terrain in a native Earth catalog."""

import argparse
from contextlib import ExitStack
from hashlib import sha256
import math
import os
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
from pyproj import CRS
import rasterio
from rasterio.enums import Resampling
from rasterio.transform import from_origin
from rasterio.warp import reproject, transform_bounds
from scipy.ndimage import distance_transform_edt

from build_coastal_earth_context import coarse_tile, smoothstep, tile_range, write_tile
from build_terrain_region import raster_paths, read
from prepare_coastal_terrain import dump, mosaic


def linear(value):
    v = value.astype(np.float32) / 255.
    return np.where(v <= .04045, v / 12.92, ((v + .055) / 1.055) ** 2.4)


def srgb(linear_rgb):
    v = np.clip(linear_rgb, 0., 1.)
    return np.rint(255. * np.where(v <= .0031308, v * 12.92, 1.055 * v ** (1. / 2.4) - .055)).astype('uint8')


def build(region_path, source_root, base_path, output, map_path, collar):
    if map_path.resolve() == base_path.resolve() or any(
            path.resolve().is_relative_to(source_root.resolve()) for path in (output, map_path)):
        raise ValueError('Publish context outside the original survey directory and into a separate catalog')
    region, catalog = read(region_path), read(base_path)
    if catalog['format'] != 'voxel-geodetic-v1' or catalog['profile'] != 'global-geodetic':
        raise ValueError('A local global-geodetic TMS raster catalog is required')
    prefix, sep, _ = catalog['imagery']['uri'].partition('/{z}/{x}/{-y}.tif')
    if not sep:
        raise ValueError('Expected local TMS imagery in {z}/{x}/{-y}.tif layout')
    base = (base_path.parent / prefix).resolve(strict=True)
    inputs = raster_paths(source_root, region['imagery'])
    lon, lat = region['center_lon_lat']
    crs = CRS.from_proj4(f'+proj=aeqd +lat_0={lat} +lon_0={lon} +datum=WGS84 +units=m')
    radius = region['span_m'] / 2. + collar
    side = math.ceil(2 * radius / 1.5)
    step = 2 * radius / side
    chart = from_origin(-radius, radius, step, step)
    with ExitStack() as stack:
        datasets = [stack.enter_context(rasterio.open(path)) for path in inputs]
        rgb, valid = mosaic(datasets, [1, 2, 3], crs, chart, (side, side))
    if not valid.any():
        raise ValueError('No measured RGB overlaps this chart')
    # Feather both the chart's outer boundary and holes in the source survey.
    # Premultiplication prevents NoData texels bleeding into the feather.
    clearance = distance_transform_edt(np.pad(valid, 1))[1:-1, 1:-1] * step
    axis = np.abs(-radius + (np.arange(side) + .5) * step)
    distance_to_edge = radius - np.maximum(axis[None, :], axis[:, None])
    weight = (smoothstep(clearance / min(160., collar)) * smoothstep(distance_to_edge / collar)).astype('float32')
    premultiplied = np.concatenate((linear(rgb) * weight, weight[None]))
    bounds = transform_bounds(crs, 'EPSG:4326', -radius, -radius, radius, radius)
    max_level = min(16, catalog['earth']['max_lod'])
    min_level = max(0, max_level - 4)
    size = 512
    counts = {}
    signature = sha256()
    output.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output) as staging:
        stage = Path(staging) / 'rgb'
        for level in range(min_level, max_level + 1):
            span = 180. / (1 << level)
            start_x, stop_x, start_y, stop_y = tile_range(bounds, level)
            counts[level] = 0
            for x in range(start_x, stop_x):
                for y in range(start_y, stop_y):
                    destination = from_origin(-180. + x * span, 90. - y * span, span / size, span / size)
                    photo = np.zeros((4, size, size), dtype='float32')
                    reproject(premultiplied, photo, src_crs=crs, src_transform=chart, dst_crs='EPSG:4326',
                              dst_transform=destination, resampling=Resampling.bilinear)
                    if photo[3].max() < .001:
                        continue
                    original = coarse_tile(base, level, x, y, 3, size, catalog['imagery']['max_level'])
                    colors = srgb(photo[:3] + (1. - photo[3]) * linear(original))
                    write_tile(stage, level, x, y, colors, destination)
                    signature.update(f'{level}/{x}/{y}'.encode())
                    signature.update(colors.tobytes())
                    counts[level] += 1
        version = f'rgb-{signature.hexdigest()[:16]}'
        if not (output / version).exists():
            stage.rename(output / version)
    # Save the destination catalog last; concurrent readers keep their original pages.
    map_path.parent.mkdir(parents=True, exist_ok=True)
    for layer in ('dem', 'imagery'):
        catalog[layer]['uri'] = os.path.relpath(base_path.parent / catalog[layer]['uri'], map_path.parent)
    provenance = catalog['earth'].get('data_provenance', {})
    for field in ('catalog', 'surveyed_coastal_transition'):
        if field in provenance:
            provenance[field] = os.path.relpath(base_path.parent / provenance[field], map_path.parent)
    if 'surveys' in provenance:
        provenance['surveys'] = [os.path.relpath(base_path.parent / path, map_path.parent) for path in provenance['surveys']]
    catalog['earth']['native_imagery_overlay'] = {
        'uri': os.path.relpath(output / version / '{z}/{x}/{-y}.tif', map_path.parent), 'min_level': min_level,
        'max_level': max_level, 'texels_per_tile': size,
    }
    report = {'region': os.path.relpath(region_path, output), 'original_catalog': os.path.relpath(base_path, output),
              'sources': [os.path.relpath(p, output) for p in inputs], 'input_spacing_m': region['imagery']['spacing_m'],
              'chart_sampling_m': step, 'collar_m': collar, 'measured_area_m2': float(valid.sum() * step ** 2),
              'display_pages_by_level': counts, 'display_version': version}
    dump(output / f'{version}.json', report)
    temporary = map_path.with_suffix('.part')
    dump(temporary, catalog)
    temporary.replace(map_path)
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('region', 'source-root', 'base-map', 'output', 'map'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--collar-m', type=float, default=600.)
    args = parser.parse_args()
    if not 100. <= args.collar_m <= 1500.:
        parser.error('collar must be between 100 and 1500 m')
    report = build(args.region, args.source_root, args.base_map, args.output, args.map, args.collar_m)
    print(report['display_version'], report['display_pages_by_level'])
