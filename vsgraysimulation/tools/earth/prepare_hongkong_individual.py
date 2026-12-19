#!/usr/bin/env python3
"""Prepare locally downloaded LandsD individual glTF models for an Earth display patch."""

import argparse
import json
from pathlib import Path
import shutil

import numpy as np
from shapely import constrained_delaunay_triangles, get_parts

from mongkok_building_assets import local_footprint, write_json


CATALOG = 'https://data.gov.hk/en-data/dataset/hk-landsd-openmap-3d-visualisation-map-individualised-models'
FOOTPRINTS = 'https://data.gov.hk/en-data/dataset/hk-landsd-openmap-landsd-building'


def gltf_bounds(model, matrix):
    corners = []
    for mesh in model['meshes']:
        for primitive in mesh['primitives']:
            bounds = model['accessors'][primitive['attributes']['POSITION']]
            a, b = bounds['min'], bounds['max']
            corners.extend([x, y, z] for x in (a[0], b[0]) for y in (a[1], b[1]) for z in (a[2], b[2]))
    if not corners:
        raise ValueError('individual glTF is missing geometry bounds')
    points = np.asarray(corners) @ matrix[:3, :3].T + matrix[:3, 3]
    if not np.isfinite(points).all():
        raise ValueError('individual glTF contains non-finite positions')
    return points.min(axis=0).tolist(), points.max(axis=0).tolist()


def prepare_model(source, feature, entry, origin, height_offset, output):
    metadata = feature['attributes']
    building_id = metadata['BuildingID']
    if source.stem[1:11] != metadata['GeoRefNo']:
        raise ValueError(f'{source.name} does not match official building block {building_id}')
    if source.stem[11:13] != {'Tower': '01', 'Podium': '02'}[metadata['BuildingBlockType']]:
        raise ValueError(f'{source.name} has the wrong tower/podium designation for {building_id}')
    model = json.loads(source.read_text())
    root_index, = model['scenes'][model.get('scene', 0)]['nodes']
    node = model['nodes'][root_index]
    children = [model['nodes'][i] for i in node['children']]
    if any(set(child) - {'mesh', 'name'} for child in children):
        raise ValueError(f'{source.name} uses a nested or transformed mesh outside the LandsD sheet format')
    matrix = np.array(node['matrix'], dtype=float).reshape((4, 4), order='F')
    # The official root already maps the native survey axes to E, up, −N.
    expected_orientation = [[1, 0, 0], [0, 0, 1], [0, -1, 0]]
    if not np.allclose(matrix[:3, :3], expected_orientation):
        raise ValueError(f'{source.name} has an unexpected georeferencing orientation')
    matrix[:3, 3] += [-origin[0], height_offset, origin[1]]
    node['matrix'] = matrix.reshape(-1, order='F').tolist()

    lower, upper = gltf_bounds(model, matrix)
    polygons, _, _ = local_footprint(feature, origin, height_offset)
    identifier = f'mongkok-official-{building_id}'
    folder = output / identifier
    folder.mkdir()
    for material in model['materials']:
        pbr = material['pbrMetallicRoughness']
        if 'baseColorTexture' not in pbr:
            raise ValueError(f'{source.name} uses a material without a LandsD color texture')
        pbr['metallicFactor'] = 0.
    for resource in [*model['buffers'], *model['images']]:
        uri = resource['uri']
        if Path(uri).name != uri or uri in ('', '.', '..'):
            raise ValueError(f'{source.name} has a non-local resource URI')
        shutil.copyfile(source.parent / uri, folder / uri)
    write_json(folder / source.name, model)

    cell = entry.get('voxel_cell_m', .22)
    asset = {'id': identifier, 'path': (folder / source.name).relative_to(output).as_posix(),
             'voxel_cell_m': cell, 'visual_surface_texels': True, 'visual_surface_fine_texels': True}
    # A podium is allowed to sit below a separately modeled tower. Carving ends above the podium only.
    cutout_max = entry.get('cutout_max_y_m', upper[1] + .5)
    height_limits = {'max_y_m': cutout_max}
    if 'cutout_min_y_m' in entry:
        height_limits['min_y_m'] = entry['cutout_min_y_m']
    cutouts = [{'polygon_xz_m': list(triangle.exterior.coords)[:3], **height_limits}
               for polygon in polygons for triangle in get_parts(constrained_delaunay_triangles(polygon))]
    evidence = {'id': identifier, 'building_id': building_id, 'georef_no': metadata['GeoRefNo'],
                'source_glTF': str(source), 'model_bounds_xyz_m': [lower, upper],
                'survey_height_range_hkpd_m': [metadata['BaseHeight'], metadata['TopHeight']],
                'cutout_height_limits_m': height_limits}
    return asset, cutouts, evidence


def prepare(plan_path, footprint_path, output):
    plan = json.loads(plan_path.read_text())
    document = json.loads(footprint_path.read_text())
    features = {feature['attributes']['BuildingID']: feature for feature in document['features']}
    entries = plan['buildings']
    if not entries or len({entry['id'] for entry in entries}) != len(entries):
        raise ValueError('the selected building IDs must be nonempty and unique')
    output.mkdir(parents=True)
    assets, cutouts, evidence = [], [], []
    for entry in entries:
        source = (plan_path.parent / entry['path']).resolve(strict=True)
        asset, cuts, note = prepare_model(source, features[entry['id']], entry, plan['hk1980_anchor_en'],
                                          plan['estimated_vertical_offset_m'], output)
        assets.append(asset)
        cutouts.extend(cuts)
        evidence.append(note)
    write_json(output / 'assets.json', {'anchor': plan['anchor'], 'assets': assets})
    write_json(output / 'integration.json', {'cutouts': cutouts})
    write_json(output / 'provenance.json', {
        'model_source': CATALOG, 'footprint_source': FOOTPRINTS,
        'attribution': '© Government of the Hong Kong Special Administrative Region, Lands Department, DATA.GOV.HK',
        'frame': 'HK1980 grid shifted to local east/up/south; height uses a declared display alignment estimate.',
        'estimated_vertical_offset_m': plan['estimated_vertical_offset_m'],
        'materials': 'Published photographic color textures and roughness; metallic set to zero for display.',
        'buildings': evidence,
    })


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('plan', type=Path)
    parser.add_argument('footprints', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    prepare(args.plan, args.footprints, args.output)
