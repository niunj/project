#!/usr/bin/env python3
"""Build a render-only geodetic context around an existing coastal voxel scene."""

import argparse
from contextlib import ExitStack
from functools import lru_cache
from hashlib import sha256
import json
import math
import os
from pathlib import Path

import numpy as np
from pyproj import CRS
import rasterio
from rasterio.enums import ColorInterp, Resampling
from rasterio.transform import from_origin
from rasterio.vrt import WarpedVRT
from rasterio.warp import transform_bounds
from rasterio.windows import Window
from scipy.ndimage import map_coordinates


def smoothstep(value):
    value = np.clip(value, 0., 1.)
    return value * value * (3. - 2. * value)


def boundary_distance(x, y, bounds):
    west, south, east, north = bounds
    return np.minimum(np.minimum(x - west, east - x)[None, :],
                      np.minimum(y - south, north - y)[:, None])


def tile_range(bounds, level):
    west, south, east, north = bounds
    span = 180 / (1 << level)
    return (math.floor((west + 180) / span), math.ceil((east + 180) / span),
            math.floor((90 - north) / span), math.ceil((90 - south) / span))


def dataset_bounds(dataset):
    horizontal = CRS.from_wkt(dataset.crs.wkt).to_2d()
    return transform_bounds(horizontal, 'EPSG:4326', *dataset.bounds)


def open_views(stack, datasets, transform, width, height, resampling=Resampling.bilinear):
    return [(dataset_bounds(ds), stack.enter_context(WarpedVRT(
        ds, src_crs=CRS.from_wkt(ds.crs.wkt).to_2d().to_wkt(), crs='EPSG:4326',
        transform=transform, width=width, height=height, dtype='float32', nodata=np.nan,
        resampling=resampling))) for ds in datasets]


def read_sources(views, window, tile_bounds, bands):
    size = int(window.width)
    output = np.full((len(bands), size, size), np.nan, dtype=np.float32)
    west, south, east, north = tile_bounds
    for (left, bottom, right, top), view in views:
        if right < west or left > east or top < south or bottom > north:
            continue
        pixels = view.read(bands, window=window)
        valid = np.isfinite(pixels).all(axis=0)
        if ColorInterp.alpha in view.colorinterp:
            alpha = view.colorinterp.index(ColorInterp.alpha)+1
            valid &= view.read(alpha, window=window) > 0.
        output[:, valid] = pixels[:, valid]
    return output


@lru_cache(maxsize=16)
def coarse_raster(path, count):
    with rasterio.open(path) as raster:
        return raster.read(tuple(range(1, count+1)))


def coarse_tile(root, level, x, y, count, size, max_parent_level=None):
    elevation = count == 1
    if max_parent_level is None:
        max_parent_level = 5 if elevation else 3
    for parent in range(min(level, max_parent_level), -1, -1):
        divisor = 1 << (level-parent)
        path = root/str(parent)/str(x//divisor)/f'{(1 << parent)-1-y//divisor}.tif'
        if path.is_file():
            break
    else:
        raise FileNotFoundError(f'Missing global parents for {root}/{level}/{x}/{y}')
    source = coarse_raster(path, count)
    point = np.linspace(0., 1., size) if elevation else (np.arange(size)+.5)/size
    u, v = (x % divisor + point)/divisor, (y % divisor + point)/divisor
    # The geodetic reader defines these sample domains independently for
    # DEM edge vertices and imagery texel centres.
    if elevation:
        u *= source.shape[2]-1
        v *= source.shape[1]-1
    else:
        u = u*source.shape[2]-.5
        v = v*source.shape[1]-.5
    yy, xx = np.meshgrid(v, u, indexing='ij')
    return np.array([map_coordinates(channel, (yy, xx), order=1, mode='nearest',
                                    output=np.float32) for channel in source])


def write_tile(root, level, x, y, pixels, transform):
    count, height, width = pixels.shape
    path = root/str(level)/str(x)/f'{(1 << level)-1-y}.tif'
    if any(folder.is_symlink() for folder in (path.parent, path.parent.parent)):
        raise RuntimeError(f'Refusing to overwrite original global data via {path}')
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.part')
    with rasterio.open(temporary, 'w', driver='GTiff', width=width, height=height, count=count,
                       dtype=pixels.dtype, crs='EPSG:4326', transform=transform,
                       compress='deflate', predictor=3 if count == 1 else 2) as output:
        output.write(pixels)
    temporary.replace(path)


def publish_layer(output, coarse, datasets, geoid, water_masks, local, levels, bounds, centre, sea_level):
    elevation = geoid is not None
    count = 1 if elevation else 3
    size = 33 if elevation else 128
    for source in coarse.iterdir():
        if source.is_dir() and source.name.isdecimal():
            link = output/source.name
            if not link.exists():
                link.symlink_to(source.resolve(), target_is_directory=True)
    summary = {}
    for level in levels:
        # Only near the source LiDAR do fine pages improve silhouette fidelity.
        # Medium regional and very local bands both overlap their parents.
        radius = .2 if level >= 13 else .5 if level == 12 else 180.
        lon, lat = centre
        footprint = (max(bounds[0], lon-radius), max(bounds[1], lat-radius),
                     min(bounds[2], lon+radius), min(bounds[3], lat+radius))
        if level >= 14:
            footprint = (lon-.052, lat-.066, lon+.061, lat+.066)
        x0, x1, y0, y1 = tile_range(footprint, level)
        span = 180 / (1 << level)
        segments = size-1 if elevation else size
        step = span/segments
        left, top = -180 + x0*span, 90 - y0*span
        transform = from_origin(left-(step/2 if elevation else 0.),
                                top+(step/2 if elevation else 0.), step, step)
        width = (x1-x0)*segments+int(elevation)
        height = (y1-y0)*segments+int(elevation)
        with ExitStack() as stack:
            primary = open_views(stack, datasets, transform, width, height)
            if elevation:
                correction = open_views(stack, [geoid], transform, width, height)
                water = open_views(stack, water_masks, transform, width, height, Resampling.nearest)
                lidar, nz_geoid = local
                lidar_views = open_views(stack, [lidar], transform, width, height)
                nz_views = open_views(stack, [nz_geoid], transform, width, height)
                lidar_coverage = lidar_views[0][0]
            for y in range(y0, y1):
                for x in range(x0, x1):
                    west, north = -180+x*span, 90-y*span
                    tile_bounds = (west-step, north-span-step, west+span+step, north+step)
                    window = Window((x-x0)*segments, (y-y0)*segments, size, size)
                    coordinates = (np.arange(size) + (0. if elevation else .5))*step
                    longitude, latitude = west+coordinates, north-coordinates
                    edge = smoothstep(boundary_distance(longitude, latitude, bounds)/.075)
                    pixels = read_sources(primary, window, tile_bounds, tuple(range(1, count+1)))
                    if elevation:
                        offset = read_sources(correction, window, tile_bounds, (1,))
                        category = read_sources(water, window, tile_bounds, (1,))
                        # Use the accompanying WBM class 1 for ocean. This
                        # leaves all observed land, lake and river heights intact.
                        ocean = category == 1.
                        pixels = np.where(ocean, offset-120., pixels+offset)
                        lidar_height = read_sources(lidar_views, window, tile_bounds, (1,))
                        if np.isfinite(lidar_height).any():
                            nz_offset = read_sources(nz_views, window, tile_bounds, (1,))
                            # Preserve the geodetic tie to the existing calibrated
                            # local water level and use the observed land relief.
                            lidar_height = np.where(lidar_height <= .12,
                                                   nz_offset+sea_level-1.5, lidar_height+nz_offset)
                            weight = smoothstep(boundary_distance(longitude, latitude, lidar_coverage)/.003)
                            weight = np.where(np.isfinite(lidar_height[0]), weight, 0.)
                            pixels = np.where(weight > 0.,
                                              np.where(np.isfinite(pixels), pixels, lidar_height)*(1.-weight)+
                                              np.nan_to_num(lidar_height)*weight, pixels)
                    valid = np.isfinite(pixels).all(axis=0)
                    weight = np.where(valid, edge, 0.)
                    if not np.any(weight > 0.):
                        continue
                    if not np.all(weight == 1.):
                        parent = coarse_tile(coarse, level, x, y, count, size)
                        pixels = parent*(1.-weight)+np.nan_to_num(pixels)*weight
                    if elevation:
                        pixels = pixels.astype(np.float32)
                    else:
                        pixels = np.clip(np.rint(pixels), 0, 255).astype(np.uint8)
                    write_tile(output, level, x, y, pixels, rasterio.windows.transform(window, transform))
                    summary[level] = summary.get(level, 0)+1
        print(output.name, 'level', level, 'tiles', summary.get(level, 0), flush=True)
    return summary


def provenance(datasets):
    values = []
    for ds in datasets:
        checksum = sha256()
        with open(ds.name, 'rb') as stream:
            for block in iter(lambda: stream.read(1024*1024), b''):
                checksum.update(block)
        values.append({'path': str(Path(ds.name).resolve()), 'source_spacing': ds.res,
                       'bounds_wgs84': dataset_bounds(ds), 'sha256': checksum.hexdigest()})
    return values


def build(args):
    output = args.output.resolve()
    rgb = args.coarse_root.resolve()/'worldTexture_tiff'
    dem = args.coarse_root.resolve()/'worldHeight'
    for path in (rgb, dem):
        if not path.is_dir():
            raise FileNotFoundError(path)
    with ExitStack() as stack:
        open_raster = lambda path: stack.enter_context(rasterio.open(path.resolve(strict=True)))
        dsm = [open_raster(path) for path in args.dsm]
        water_masks = [open_raster(path) for path in args.water_mask]
        def grid(dataset):
            return dataset.crs.to_wkt(), tuple(dataset.transform), dataset.width, dataset.height
        if {grid(ds) for ds in dsm} != {grid(ds) for ds in water_masks}:
            raise ValueError('Each Copernicus DEM geocell needs its aligned WBM geocell')
        imagery = [open_raster(path) for path in args.rgb]
        lidar = open_raster(args.lidar)
        egm2008, nz_geoid = open_raster(args.egm2008), open_raster(args.nz_geoid)
        output.mkdir(parents=True, exist_ok=False)
        for kind in ('dem', 'rgb'):
            (output/kind).mkdir()
        parameters = (args.bounds, args.centre, args.sea_level)
        height_pages = publish_layer(output/'dem', dem, dsm, egm2008, water_masks, (lidar, nz_geoid),
                                     range(6, args.max_level+1), *parameters)
        color_pages = publish_layer(output/'rgb', rgb, imagery, None, (), None,
                                    range(6, min(args.max_level, 13)+1), *parameters)
        records = {'source_dsm': provenance(dsm), 'source_rgb': provenance(imagery),
                   'source_lidar': provenance([lidar]), 'source_water_masks': provenance(water_masks),
                   'vertical_grids': provenance([egm2008, nz_geoid]),
                   'bounds_wgs84': args.bounds, 'terrain_pages': height_pages, 'imagery_pages': color_pages,
                   'global_fallback_root': str(args.coarse_root.resolve()),
                   'vertical_datum': 'Regional DEM converted to WGS84 ellipsoid. Legacy global datum retained outside.',
                   'ocean_dem_placeholder': 'Open sea is below the water surface for display; no measured seabed.',
                   'physics': 'No edits to the published local voxel scene, occupancy or collision.',
                   'attribution': ['produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and '
                                   '© Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS '
                                   'by the European Union and ESA; all rights reserved.',
                                   'LINZ NZ 10m Satellite Imagery 2024-2025, derived from ESA Sentinel-2 (CC BY 4.0)',
                                   'Canterbury Kaikōura and Waimakariri LiDAR 1 m DEM 2022 (CC BY 4.0)']}
    manifest = output/'provenance.json'
    manifest.write_text(json.dumps(records, ensure_ascii=False, indent=2)+'\n')
    catalog = {'format': 'voxel-geodetic-v1', 'profile': 'global-geodetic', 'cells_per_tile': 32,
               'texels_per_tile': 128, 'vertical_step_m': 5, 'peripheral_lod_delta': 1,
               'dem': {'uri': 'dem/{z}/{x}/{-y}.tif', 'max_level': args.max_level},
               'imagery': {'uri': 'rgb/{z}/{x}/{-y}.tif', 'max_level': min(13, args.max_level)},
               'earth': {'backend': 'voxel', 'orbital_preview': True, 'strict': True, 'vertical_datum': 'unknown',
                         'provenance_assumed': True, 'min_lod': 6, 'max_lod': args.max_level, 'initial_lod': 12,
                         'native_resident_tiles': args.resident_tiles,
                         'native_height_bounds_m': [-12000, 10000],
                         'native_high_detail': {'fallback_max_level': 5, 'bounds': args.bounds},
                         'data_provenance': {'catalog': 'provenance.json', 'role': 'background display'}}}
    catalog_path = output/'coastal-context.map.json'
    temporary = catalog_path.with_suffix('.part')
    temporary.write_text(json.dumps(catalog, ensure_ascii=False, indent=2)+'\n')
    os.replace(temporary, catalog_path)
    print(catalog_path, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--coarse-root', type=Path, required=True)
    parser.add_argument('--dsm', nargs='+', type=Path, required=True, help='Copernicus GLO-30 EGM2008 COGs')
    parser.add_argument('--water-mask', nargs='+', type=Path, required=True, help='Matching GLO-30 water body masks')
    parser.add_argument('--rgb', nargs='*', type=Path, required=True, help='LINZ Sentinel-2 RGB COGs')
    parser.add_argument('--lidar', type=Path, required=True, help='LiDAR DEM with NZVD2016 heights')
    parser.add_argument('--egm2008', type=Path, required=True)
    parser.add_argument('--nz-geoid', type=Path, required=True)
    parser.add_argument('--bounds', type=float, nargs=4, required=True, metavar=('W', 'S', 'E', 'N'))
    parser.add_argument('--centre', type=float, nargs=2, required=True, metavar=('LON', 'LAT'))
    parser.add_argument('--sea-level', type=float, required=True, help='Local mean sea level in NZVD2016 metres')
    parser.add_argument('--max-level', type=int, choices=range(12, 16), default=14)
    parser.add_argument('--resident-tiles', type=int, default=640, help='Native CPU tile cache capacity (64–2048)')
    options = parser.parse_args()
    west, south, east, north = options.bounds
    lon, lat = options.centre
    if not (-180. < west < lon < east < 180. and -90. < south < lat < north < 90.):
        parser.error('The local centre must lie inside the regional bounds')
    if not 64 <= options.resident_tiles <= 2048:
        parser.error('Native CPU tile cache capacity must be in [64, 2048]')
    build(options)
