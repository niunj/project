#!/usr/bin/env python3
"""Bake one source-aligned pavement material per coastal terrain tile."""

import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image
from pyproj import Transformer
import rasterio
from rasterio.features import rasterize
from rasterio.transform import from_origin
from shapely.geometry import box, shape
from shapely.ops import transform

from kaikoura_pilot_roads import (
    PROFILE_STEP, SOURCE_URL, SPACING, extract_pavement, line_parts, pavement_and_paint, scene_rgb,
)


def bake(scene_path, roads_path, bounds, output):
    scene = json.loads(scene_path.read_text())
    source = scene_path.parent
    study = box(bounds[0], -bounds[3], bounds[2], -bounds[1])
    margin = 16.
    buffer = (bounds[0]-margin, bounds[1]-margin, bounds[2]+margin, bounds[3]+margin)
    analysis = np.asarray(scene_rgb(source, scene, buffer, PROFILE_STEP, require_coverage=False),
                          dtype=np.float32)/255.
    with rasterio.open(source/'terrain-ellipsoid.tif') as dem:
        project = Transformer.from_crs(4326, dem.crs, always_xy=True).transform
    polygons, stations, measured = [], [], []
    for feature in json.loads(roads_path.read_text())['features']:
        road = transform(project, shape(feature['geometry']))
        candidates = list(line_parts(road.intersection(study.buffer(3.))))
        props = feature['properties']
        pieces, sections = extract_pavement(candidates, analysis, (buffer[0], -buffer[1]),
                                           props.get('road_name_type')=='Accessway')
        lengths = [section[3].intersection(study).length for section in sections]
        if not any(lengths):
            continue
        polygons.extend(pieces)
        stations.extend(sections)
        measured.append({
            'linz_road_id': props['road_id'], 'name': props['full_road_name'],
            'centerline_m': round(road.intersection(study).length, 2),
            'pavement_inferred_m': round(sum(lengths), 2),
            'both_edges_supported_m': round(sum(length for section, length in zip(sections, lengths)
                                               if section[4]), 2),
            'chart_xz_m': [[[x, -north] for x, north in line.coords]
                           for line in line_parts(road.intersection(study))],
        })
    if not polygons:
        raise ValueError('No pavement supported by the supplied orthophoto and centre lines')

    tiles, paved_pixels, paint_pixels = [], 0, 0
    for obj in scene['objects']:
        if obj['role']!='terrain':
            continue
        region = obj['source']['earth']['coverage']
        left = max(bounds[0], region['min_x'])
        top = max(bounds[1], region['min_z'])
        right = min(bounds[2], region['max_x'])
        bottom = min(bounds[3], region['max_z'])
        if left>=right or top>=bottom:
            continue
        if not any(polygon.intersects(box(left, -bottom, right, -top)) for polygon in polygons):
            continue
        # A halo supplies the same image neighbourhood and cross-section
        # support on either side of a published terrain tile boundary.
        halo = 8.
        rectangle = (left-halo, top-halo, right+halo, bottom+halo)
        rgb = scene_rgb(source, scene, rectangle, SPACING, require_coverage=False)
        mask = rasterize(polygons, out_shape=(rgb.height, rgb.width),
                         transform=from_origin(rectangle[0], -rectangle[1], SPACING, SPACING),
                         dtype='uint8').astype(bool)
        cut = round(halo/SPACING)
        view = np.s_[cut:rgb.height-cut, cut:rgb.width-cut]
        if not mask[view].any():
            continue
        overlay, paint, _ = pavement_and_paint(np.asarray(rgb), mask, stations, rectangle)
        cropped = overlay.crop((cut, cut, rgb.width-cut, rgb.height-cut))
        if not cropped.getchannel('A').getbbox():
            continue
        folder = output/obj['id']
        folder.mkdir(parents=True, exist_ok=True)
        cropped.save(folder/'roads-overlay.png', compress_level=3)
        Image.fromarray(mask[view].astype(np.uint8)*255).save(folder/'roads-pavement-mask.png')
        Image.fromarray(paint[view].astype(np.uint8)*255).save(folder/'roads-observed-paint-mask.png')
        manifest = folder/'roads-overlay.json'
        manifest.write_text(json.dumps({'format':'coastal-road-pilot-v1',
            'bounds_xz_m':[left, top, right, bottom], 'pixel_spacing_m':SPACING,
            'geo_anchor':scene['geo_anchor']}, indent=2)+'\n')
        tiles.append(str(manifest.relative_to(output)))
        paved_pixels += int(mask[view].sum())
        paint_pixels += int(paint[view].sum())
    (output/'roads.json').write_text(json.dumps({
        'format':'coastal-tiled-roads-v1', 'bounds_xz_m':bounds, 'tiles':tiles, 'roads':measured,
        'pavement_m2':round(paved_pixels*SPACING**2, 2), 'markings_m2':round(paint_pixels*SPACING**2, 2),
        'centreline_source':SOURCE_URL, 'centreline_file':str(roads_path.resolve()),
        'limitations':'Widths and markings are derived from imagery; pavement follows the supplied DTM.',
    }, ensure_ascii=False, indent=2)+'\n')
    print(f'{len(measured)} road records, {len(tiles)} terrain pages')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scene', type=Path, required=True)
    parser.add_argument('--roads', type=Path, required=True)
    parser.add_argument('--bounds', type=float, nargs=4, required=True)
    parser.add_argument('--out', type=Path, required=True)
    options = parser.parse_args()
    options.out.mkdir(parents=True, exist_ok=True)
    bake(options.scene, options.roads, options.bounds, options.out)
