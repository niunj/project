#!/usr/bin/env python3
"""Cook orthophotos and a bare-earth DEM into a coastal voxel scene and display pages."""

import argparse
from contextlib import ExitStack
from datetime import datetime, timezone
from hashlib import sha256
import json
import math
import os
from pathlib import Path

import numpy as np
from PIL import Image
from pyproj import CRS
import rasterio
from rasterio.enums import ColorInterp, Resampling
from rasterio.transform import array_bounds, from_origin
from rasterio.vrt import WarpedVRT
from rasterio.warp import reproject, transform_bounds
from scipy.ndimage import binary_propagation, distance_transform_edt


WATER_EPSILON = .12
SUBMERGED_CUT_M = .85
LOCAL_TEXTURE_EDGE = 512


def terrain_layout(span, cell, dem_spacing, ortho_spacing):
    """Keep both texture pages and shared-edge Earth height grids in range."""
    sub = min(8, max(1, round(cell/dem_spacing)))
    for divisions in range(1, 17):
        if span % divisions:
            continue
        tile_span = span // divisions
        cells = round(tile_span/cell)
        if cells < 1 or not math.isclose(cells*cell, tile_span, rel_tol=1.e-10):
            continue
        nodes = cells*sub + 1  # Adjacent patches share the terminal sample.
        texels = math.ceil(tile_span/ortho_spacing - 1.e-8)
        if nodes <= 1025 and 2 <= texels <= 4096:
            return divisions, tile_span, sub, nodes, texels
    raise ValueError('Cannot tile this span on cell boundaries within 1025 height nodes '
                     'and 4096 image pixels per side (up to 16 tiles per axis)')


def dump(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + '\n', encoding='utf-8')


def source_info(readers):
    result = []
    for source in readers:
        with open(source.name, 'rb') as stream:
            checksum = sha256()
            for chunk in iter(lambda: stream.read(1024 * 1024), b''):
                checksum.update(chunk)
        result.append({'path': source.name, 'sha256': checksum.hexdigest(), 'crs': str(source.crs),
                       'size': [source.width, source.height], 'pixel_size_source_units': list(source.res)})
    return result


def mosaic(sources, bands, crs, transform, shape):
    rgb = len(bands) == 3
    result = np.zeros((len(bands), *shape), dtype=np.uint8 if rgb else np.float32)
    valid = np.zeros(shape, dtype=bool)
    west, south, east, north = array_bounds(*shape, transform)
    for source in sources:
        if not source.crs or source.count < max(bands):
            raise ValueError(f'Raster has no usable CRS or required bands: {source.name}')
        if rgb and any(source.dtypes[i-1] != 'uint8' for i in bands):
            raise ValueError(f'Orthophoto requires three 8-bit colour bands: {source.name}')
        horizontal = CRS.from_wkt(source.crs.wkt).to_2d().to_wkt()
        left, bottom, right, top = transform_bounds(horizontal, crs, *source.bounds)
        if right <= west or left >= east or top <= south or bottom >= north:
            continue
        with WarpedVRT(source, src_crs=horizontal, crs=crs, transform=transform, height=shape[0], width=shape[1],
                       add_alpha=ColorInterp.alpha not in source.colorinterp,
                       resampling=Resampling.bilinear) as view:
            # GDAL can report an all-valid dataset mask for a warped single-band
            # Float32 DEM even when the separate alpha band marks empty pixels.
            # Read that band so adjoining rasters cannot overwrite measured heights.
            alpha_band = view.colorinterp.index(ColorInterp.alpha) + 1
            coverage = view.read(alpha_band) > 0
            if not np.any(coverage):
                continue
            pixels = view.read(bands)
            if not rgb:
                coverage &= np.isfinite(pixels[0])
            result[:, coverage] = pixels[:, coverage]
            valid |= coverage
    return result, valid


def write_tiff(path, pixels, crs, transform):
    bands, height, width = pixels.shape
    with rasterio.open(path, 'w', driver='GTiff', width=width, height=height, count=bands,
                       dtype=pixels.dtype, crs=crs, transform=transform, compress='deflate', tiled=True) as dataset:
        if bands == 3:
            dataset.colorinterp = (ColorInterp.red, ColorInterp.green, ColorInterp.blue)
        dataset.write(pixels)


def coastal_water(height, valid, limit):
    # Follow exterior sea cells through the raster. Interior overlaps or gaps
    # stay visible as data errors instead of becoming artificial ponds.
    candidate = ~valid | (height <= limit)
    boundary = np.zeros_like(candidate)
    boundary[[0, -1], :] = candidate[[0, -1], :]
    boundary[:, [0, -1]] = candidate[:, [0, -1]]
    sea = binary_propagation(boundary, mask=candidate)
    if np.any(~valid & ~sea):
        raise ValueError('Interior LiDAR holes need a valid elevation source')
    return sea


def map_document(name, layers, provenance):
    return {'schema': 'vsgraysim.earth.map', 'version': 1, 'name': name,
            'earth': {'strict': True, 'vertical_datum': 'ellipsoidal', 'data_provenance': provenance},
            'layers': [{'type': layer, 'uri': uri} for layer, uri in layers]}


def positions(height, land, x, z, half):
    relief = np.where(land, height, -1.e6)
    # The highest area away from the crop boundary gives the camera enough
    # room to see the slope and nearby shore together.
    interior = (np.abs(x)[None, :] < .78*half) & (np.abs(z)[:, None] < .78*half)
    ridge = np.unravel_index(np.argmax(np.where(interior, relief, -1.e6)), relief.shape)
    distances = np.hypot(x[None, :]-x[ridge[1]], z[:, None]-z[ridge[0]])
    preferred = ~land & (np.abs(x)[None, :] < .9*half) & (np.abs(z)[:, None] < .9*half)
    if not preferred.any():
        preferred = ~land
    sea = np.unravel_index(np.argmin(np.where(preferred, np.abs(distances-430), 1.e6)), relief.shape)
    target = np.array([x[ridge[1]], height[ridge], z[ridge[0]]], dtype=float)
    origin = np.array([x[sea[1]], 0., z[sea[0]]], dtype=float)
    direction = origin-target
    direction[1] = 0.
    direction /= np.linalg.norm(direction)
    offshore = distance_transform_edt(land, sampling=abs(x[1]-x[0]))
    hdist = np.hypot(x[None, :]-origin[0], z[:, None]-origin[2])
    shore = land & interior & (offshore < 32.) & (height < 35.)
    close = np.unravel_index(np.argmin(np.where(shore, hdist, 1.e6)), relief.shape)
    look = np.array([x[close[1]], height[close], z[close[0]]], dtype=float) if shore.any() else target.copy()
    near_shore = look + direction*32
    near_distances = np.hypot(x[None, :]-near_shore[0], z[:, None]-near_shore[2])
    near_index = np.unravel_index(np.argmin(np.where(~land, near_distances, 1.e6)), relief.shape)
    low_eye = [float(x[near_index[1]]), 5.5, float(z[near_index[0]])]
    climb = np.array([target[0], target[1]+9., target[2]])
    overview = origin + direction*480 + np.array([0., max(370., target[1]+255.), 0.])
    return [
        {'name': '海岸与山脊', 'eye_m': (origin+[0., max(85., target[1]*.58), 0.]).tolist(),
         'target_m': ((target+look)*.5).tolist(), 'fov_y': 52.},
        {'name': '贴水看岸线', 'eye_m': low_eye,
         'target_m': (look+[0., 4., 0.]).tolist(), 'fov_y': 49.},
        {'name': '越过山脊', 'eye_m': climb.tolist(), 'target_m': (origin+[0., 6., 0.]).tolist(), 'fov_y': 57.},
        {'name': '样区鸟瞰', 'eye_m': overview.tolist(), 'target_m': ((target+look)*.45).tolist(), 'fov_y': 52.},
    ]


def prepare(args, dem, photos, geoid, *, coastal=True, authoring_bounds=None):
    lon, lat = args.center
    span = args.span
    divisions, tile_span, sub, nodes, texels = terrain_layout(
        span, args.cell, args.dem_spacing, args.ortho_spacing)
    half = span / 2
    crs = CRS.from_proj4(f'+proj=aeqd +lat_0={lat} +lon_0={lon} +datum=WGS84 +units=m').to_wkt()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    inputs = json.loads(args.provenance.read_text())
    padding = 16
    full = span + 2 * padding
    dem_size = math.ceil(full/args.dem_spacing)
    dem_step = full/dem_size
    dem_origin = from_origin(-half-padding, half+padding, dem_step, dem_step)
    (orthometric,), height_valid = mosaic(dem, [1], crs, dem_origin, (dem_size, dem_size))
    correction = np.zeros_like(orthometric)
    if geoid is not None:
        (correction,), geoid_valid = mosaic([geoid], [1], crs, dem_origin, orthometric.shape)
        if not np.all(geoid_valid):
            raise ValueError('Vertical datum correction grid does not cover the sample')
        correction *= args.geoid_sign
    elif coastal:
        raise ValueError('Coastal terrain requires a geoid grid to place its orthometric sea reference')
    water_cut = args.water_cut if args.water_cut is not None else args.sea_level+WATER_EPSILON
    if not coastal and not np.all(height_valid):
        raise ValueError('Inland elevation contains uncovered pixels in the requested terrain or padding')
    sea = coastal_water(orthometric, height_valid, water_cut) if coastal else np.zeros_like(height_valid)
    shore_margin = (distance_transform_edt(~sea)*dem_step <= 6.).astype(np.uint8)
    x = -half-padding + (np.arange(dem_size)+.5)*dem_step
    z = x.copy()
    west, north, east, south = authoring_bounds or [-half, -half, half, half]
    exact = ((x[None, :] >= west) & (x[None, :] < east) &
             (z[:, None] >= north) & (z[:, None] < south))
    if not np.any(exact):
        raise ValueError('No height samples in the authoring extent')
    sea_fraction = float(np.count_nonzero(sea & exact)/np.count_nonzero(exact))
    terrain = orthometric[exact & ~sea]
    if not len(terrain):
        raise ValueError('The authoring extent contains no land elevation samples')
    midpoint = int(dem_size/2)
    anchor_height = args.sea_level if coastal else orthometric[midpoint, midpoint]
    anchor = [lat, lon, float(correction[midpoint, midpoint] + anchor_height), 0.]
    sea_datum = correction + args.sea_level
    # Bare-earth surveys do not establish seabed heights. A short submerged
    # continuation of the coast keeps the occupancy cutoff below moving water.
    shore_depth = np.clip(distance_transform_edt(sea)*dem_step*.26, .18, 1.5)
    ellipsoidal = np.where(sea, sea_datum-shore_depth, orthometric+correction).astype(np.float32)
    write_tiff(out/'terrain-ellipsoid.tif', ellipsoidal[None], crs, dem_origin)
    write_tiff(out/'land-mask.tif', (~sea & height_valid)[None].astype(np.uint8), crs, dem_origin)
    write_tiff(out/'elevation-valid.tif', height_valid[None].astype(np.uint8), crs, dem_origin)
    if coastal:
        write_tiff(out/'mean-sea-ellipsoid.tif', sea_datum[None], crs, dem_origin)
        write_tiff(out/'shore-cut-ellipsoid.tif', (sea_datum-SUBMERGED_CUT_M)[None].astype(np.float32), crs, dem_origin)

    provenance = {'elevation_source_m': args.dem_spacing, 'ortho_source_m': args.ortho_spacing,
                  'input_metadata': inputs, 'elevation_rasters': source_info(dem), 'ortho_rasters': source_info(photos),
                  'geoid_raster': source_info([geoid])[0] if geoid else None,
                  'geoid_correction_sign': args.geoid_sign if geoid else None,
                  'sea_reference': f'{args.sea_level:g} m in the source vertical datum; no measured tides or bathymetry',
                  'water_classification': 'Exterior-connected low elevation or nodata in the survey raster.',
                  'water_classification_height_m': water_cut,
                  'submerged_cut_m': SUBMERGED_CUT_M,
                  'submerged_extent': 'Computational shore continuation below the mean surface.',
                  'shore_imagery_gap': 'Small gaps within 6 m of water use nearest measured colour up to 1 m away, then a neutral rock colour.',
                  'local_image_projection': 'WGS84 azimuthal equidistant. Original-photo-derived RGB with bilinear reprojection.'}
    sea_map = map_document('Coast mean sea datum', [('GDALElevation', 'mean-sea-ellipsoid.tif')],
                           {'sea_reference': provenance['sea_reference']})
    cut_map = map_document('Submerged coastal occupancy cut', [('GDALElevation', 'shore-cut-ellipsoid.tif')],
                           {'submerged_cut_m': SUBMERGED_CUT_M})
    if coastal:
        dump(out/'sea.map.json', sea_map)
        dump(out/'shore-cut.map.json', cut_map)
    else:
        for key in ('sea_reference', 'water_classification', 'water_classification_height_m',
                    'submerged_cut_m', 'submerged_extent', 'shore_imagery_gap'):
            provenance.pop(key)
    preview_edge = min(LOCAL_TEXTURE_EDGE, texels)
    minimum_ground = float(np.min(ellipsoidal)-anchor[2])
    bottom = math.floor((minimum_ground-2.)/args.cell)*args.cell
    all_tiles, assets, objects = [], [], []

    for row in range(divisions):
        for col in range(divisions):
            x0, z0 = col*tile_span-half, row*tile_span-half
            x1, z1 = x0+tile_span, z0+tile_span
            local = ((x[None, :] >= x0-dem_step) & (x[None, :] <= x1+dem_step) &
                     (z[:, None] >= z0-dem_step) & (z[:, None] <= z1+dem_step))
            if not np.any(local & ~sea):
                continue
            name = f'coast-r{row:02d}-c{col:02d}'
            extent = {'min_x': x0, 'min_z': z0, 'max_x': x1, 'max_z': z1}
            transform = from_origin(x0, -z0, tile_span/texels, tile_span/texels)
            image, valid = mosaic(photos, [1, 2, 3], crs, transform, (texels, texels))
            filled_land = 0
            untextured_land = 0
            gap_m = 0.
            uncovered_count = int(np.count_nonzero(~valid))
            if uncovered_count:
                water = np.zeros(valid.shape, dtype=np.uint8)
                reproject(sea.astype(np.uint8), water, src_crs=crs, src_transform=dem_origin,
                          dst_crs=crs, dst_transform=transform, resampling=Resampling.nearest)
                uncovered = ~valid & (water == 0)
                missing_land = int(np.count_nonzero(uncovered))
                if missing_land:
                    nearest_shore = np.zeros_like(water)
                    reproject(shore_margin, nearest_shore, src_crs=crs, src_transform=dem_origin,
                              dst_crs=crs, dst_transform=transform, resampling=Resampling.nearest)
                    if missing_land > .003*texels**2 or np.any(uncovered & (nearest_shore == 0)):
                        raise ValueError(f'{name} has an unmeasured land ortho area ({missing_land} pixels)')
                    distance, (near_row, near_col) = distance_transform_edt(~valid, return_indices=True)
                    nearby = uncovered & (distance*tile_span/texels <= 1.)
                    filled_land = int(np.count_nonzero(nearby))
                    untextured_land = missing_land-filled_land
                    if filled_land:
                        gap_m = float(distance[nearby].max()*tile_span/texels)
                        image[:, nearby] = image[:, near_row[nearby], near_col[nearby]]
                    image[:, uncovered & ~nearby] = np.array([107, 106, 101], dtype=np.uint8)[:, None]
                image[:, ~valid & ~uncovered] = np.array([66, 97, 112], dtype=np.uint8)[:, None]
            hd = Image.fromarray(image.transpose(1, 2, 0))
            hd.save(out/f'{name}.png', compress_level=3)
            preview = np.asarray(hd.resize((preview_edge, preview_edge), Image.Resampling.BOX))
            preview_transform = from_origin(x0, -z0, tile_span/preview_edge, tile_span/preview_edge)
            write_tiff(out/f'{name}-proxy.tif', preview.transpose(2, 0, 1), crs, preview_transform)
            dump(out/f'{name}.map.json', map_document(args.name,
                 [('GDALElevation', 'terrain-ellipsoid.tif'), ('GDALImage', f'{name}-proxy.tif')],
                 {'elevation_source_m': args.dem_spacing, 'orthophoto_source_m': args.ortho_spacing,
                  'imagery_note': 'Lightweight runtime texture; source-detail archive links separate imagery pages.',
                  'manifest': 'provenance.json'}))
            source = {'type': 'earth', 'map': f'{name}.map.json', 'mode': 'voxel', 'voxel_surface': 'smooth',
                      'cell_size_m': args.cell, 'bottom_m': bottom, 'hd_subdivisions': sub,
                      'earth': {'coverage': extent, 'grid_size': nodes, 'imagery_size': preview_edge, 'strict': True}}
            if coastal:
                source['sea_surface_mask'] = {'map': 'shore-cut.map.json', 'epsilon_m': 0.}
            objects.append({'id': name, 'role': 'terrain', 'source': source})
            all_tiles.append({'id': name, 'coverage': extent, 'ortho_texels': [texels, texels],
                              'uncovered_sea_texels': uncovered_count-filled_land-untextured_land,
                              'neighbor_filled_land_texels': filled_land,
                              'untextured_land_texels': untextured_land,
                              'neighbor_fill_max_m': gap_m, 'dem_nodes_per_side': nodes})
            assets.append({'id': name, 'path': f'{name}.png', 'allow_empty': True})
            print(f'{name}: {texels}² native RGB, {nodes}² height grid', flush=True)

    utc = args.utc.astimezone(timezone.utc)
    hours = utc.hour + utc.minute/60 + utc.second/3600
    scene = {'format': 'voxel-scene-v1', 'fixed_step_seconds': .02,
             'geo_anchor': dict(zip(('lat', 'lon', 'alt', 'heading_deg'), anchor)),
             'utc_origin': {'year': utc.year, 'month': utc.month, 'day': utc.day, 'hours_utc': hours},
             'loading': {'workers': 4}, 'objects': objects}
    if coastal:
        scene['ocean'] = {'bottom_m': -115., 'half_extent_m': 8500., 'wave_height_m': .38, 'swell_height_m': .32,
                          'wave_length_m': 21., 'swell_length_m': 63., 'wind_speed_mps': 5., 'wind_azimuth_deg': 95.,
                          'reference_surface': {'map': 'sea.map.json', 'grid_size': 33,
                                                'earth': {'coverage': {'min_x': -half, 'min_z': -half,
                                                                       'max_x': half, 'max_z': half}}},
                          'provenance': {'vertical_reference': provenance['sea_reference'],
                                         'sea_state': 'authored demonstration'}}
    dump(out/'coast.vscene.json', scene)
    dump(out/'imagery.json', {'format': 'vsgraysim-terrain-imagery-v1', 'anchor': anchor, 'assets': assets})
    center_x, center_z = (west+east)/2, (north+south)/2
    top = float(np.max(ellipsoidal[exact]))-anchor[2]
    target = [center_x, top*.5, center_z]
    viewpoints = [{'name': '样区全览', 'eye_m': [center_x, top+span*1.15, center_z+span*.04],
                   'target_m': target, 'fov_y': 55.}]
    if coastal and np.any(sea & exact):
        viewpoints = positions(ellipsoidal-anchor[2], ~sea, x, z, half)
    width_km, length_km = (east-west)/1000, (south-north)/1000
    roam = {'title': f'{args.name} · {width_km:g} × {length_km:g} 公里', 'voxel': 'coast-cap-hd.vxdraw',
            'proxy_voxel': 'coast-cap-proxy.vxdraw',
            'bounds_xz_m': [-half, -half, half, half], 'utc': utc.isoformat(),
            'weather': 'clear', 'exposure': 1., 'viewpoints': viewpoints}
    if coastal:
        roam['estimated_shore_floor_cutoff_m'] = SUBMERGED_CUT_M
    if authoring_bounds:
        roam['authoring_bounds_xz_m'] = authoring_bounds
    if args.earth_map:
        roam['earth_map'] = os.path.relpath(args.earth_map.resolve(strict=True), out)
    dump(out/'roam.json', roam)
    provenance.update({'anchor': anchor, 'bounds_xz_m': roam['bounds_xz_m'],
                       'authoring_bounds_xz_m': [west, north, east, south], 'sea_fraction': sea_fraction,
                       'valid_elevation_fraction': float(np.mean(height_valid[exact])),
                       'land_elevation_range_native_m': [float(terrain.min()), float(terrain.max())],
                       'display_dem_grid_m': args.cell/sub, 'occupancy_cell_m': args.cell,
                       'scene_texture_grid_m': tile_span/preview_edge,
                       'hd_texture_grid_m': tile_span/texels, 'tiles': all_tiles})
    dump(out/'provenance.json', provenance)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dem', action='append', required=True, type=Path)
    parser.add_argument('--ortho', action='append', required=True, type=Path)
    parser.add_argument('--geoid', required=True, type=Path)
    parser.add_argument('--geoid-sign', type=float, choices=(-1., 1.), default=1.)
    parser.add_argument('--center', nargs=2, type=float, required=True, metavar=('LON', 'LAT'))
    parser.add_argument('--span', type=int, default=1000, help='Side length of the square coastal work area in metres.')
    parser.add_argument('--dem-spacing', type=float, required=True)
    parser.add_argument('--ortho-spacing', type=float, required=True)
    parser.add_argument('--cell', type=float, default=5.)
    parser.add_argument('--sea-level', type=float, default=0.)
    parser.add_argument('--water-cut', type=float, help='Low-elevation threshold in the source datum for mapping offshore raster pixels.')
    parser.add_argument('--name', required=True)
    parser.add_argument('--utc', required=True, type=lambda value: datetime.fromisoformat(value.replace('Z', '+00:00')))
    parser.add_argument('--provenance', required=True, type=Path)
    parser.add_argument('--earth-map', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    if not 100 <= args.span <= 4000:
        parser.error('Coastal span must be between 100 and 4000 m.')
    if not all(math.isfinite(n) and n > 0 for n in (args.dem_spacing, args.ortho_spacing, args.cell)) or not args.utc.tzinfo:
        parser.error('Raster spacing and occupancy cell must be positive. UTC must include a timezone.')
    with ExitStack() as stack:
        dem = [stack.enter_context(rasterio.open(path.resolve(strict=True))) for path in args.dem]
        photos = [stack.enter_context(rasterio.open(path.resolve(strict=True))) for path in args.ortho]
        geoid = stack.enter_context(rasterio.open(args.geoid.resolve(strict=True)))
        prepare(args, dem, photos, geoid)


if __name__ == '__main__':
    main()
