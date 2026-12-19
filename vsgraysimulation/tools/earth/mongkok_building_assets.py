#!/usr/bin/env python3
"""Generate relightable streetside façades from official Mong Kok building blocks."""

import argparse
from collections import defaultdict
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image
from shapely import constrained_delaunay_triangles, get_parts, make_valid
from shapely.geometry import Polygon
from shapely.geometry.polygon import orient
from shapely.ops import unary_union

from mongkok_street_assets import Mesh, write_gltf, write_json


TEXTURES = Path(__file__).resolve().parents[2] / 'models/Environment/ModularUrbanApartments/textures'
OFFICIAL_BUILDINGS = 'https://data.gov.hk/en-data/dataset/hk-landsd-openmap-3d-visualisation-map-individualised-models'


def material_set(directory, style):
    range_color, frame_color, glazing = {
        'stone': ([.76, .75, .68, 1.], [.23, .21, .16, 1.], [.08, .14, .15, 1.]),
        'concrete': ([.66, .72, .70, 1.], [.15, .16, .16, 1.], [.065, .105, .13, 1.]),
        'curtain': ([.61, .69, .72, 1.], [.18, .21, .24, 1.], [.10, .19, .21, 1.]),
    }[style]
    white = directory / 'white.png'
    stem = TEXTURES / 'modular_urban_apartments_facade_plaster'

    def paint(color, roughness, metallic=0.):
        return {'base': white, 'color': color, 'roughness': roughness, 'metallic': metallic}

    return {
        'wall': {'base': Path(f'{stem}_diff_2k.jpg'), 'normal': Path(f'{stem}_nor_gl_2k.jpg'),
                 'orm': Path(f'{stem}_arm_2k.jpg'), 'roughness': 1., 'metallic': 0., 'color': range_color},
        'trim': paint(frame_color, .48, .48),
        'lintel': paint([.24, .25, .23, 1.], .76),
        'glass': paint(glazing, .17, .18),
        'glass-dark': paint([channel*.62 if i < 3 else 1. for i, channel in enumerate(glazing)], .18, .19),
        'roof': paint([.21, .21, .19, 1.], .91),
    }


def local_footprint(feature, anchor_en, datum_offset):
    attr = feature['attributes']
    below, above = attr['BaseHeight'], attr['TopHeight']
    if below is None or above is None or not above > below:
        raise ValueError(f'invalid official heights for block {attr["BuildingID"]}')
    rings = [[(x-anchor_en[0], anchor_en[1]-n) for x, n, *_ in ring] for ring in feature['geometry']['rings']]
    # ArcGIS exterior rings are clockwise in the source CRS. A reversed ring in this local
    # x/z chart is a hole. Treat each outer ring as a distinct building part.
    outers, holes = [], []
    for ring in rings:
        part = Polygon(ring)
        if part.exterior.is_ccw:
            outers.append(part)
        else:
            holes.append(part)
    if not outers:
        raise ValueError(f'building block has no exterior ring: {attr["BuildingID"]}')
    footprint = make_valid(unary_union(outers).difference(unary_union(holes)))
    polygons = [orient(polygon, 1.) for polygon in get_parts(footprint) if polygon.geom_type == 'Polygon']
    if not polygons:
        raise ValueError(f'empty footprint for block {attr["BuildingID"]}')
    return polygons, float(below)+datum_offset, float(above)+datum_offset


def face_profile(ring, low, high, storeys, ground_floor, style, mesh):
    for edge, (p, q) in enumerate(zip(ring, ring[1:])):
        a = np.array([p[0], 0., p[1]])
        tangent = np.array([q[0], 0., q[1]]) - a
        width = float(np.linalg.norm(tangent))
        if width < .015:
            continue
        tangent /= width
        exterior = np.array([tangent[2], 0., -tangent[0]])

        def panel(material, s0, s1, y0, y1, depth=0.):
            if s1-s0 < .005 or y1-y0 < .005:
                return
            origin = a + exterior*depth
            corners = [(s1, y0), (s0, y0), (s0, y1), (s1, y1)]
            vertices = [origin+tangent*s+np.array([0., y, 0.]) for s, y in corners]
            mesh[material].quad(vertices, [(s*.44, -y*.44) for s, y in corners])

        def bar(material, s0, s1, y0, y1, depth):
            if s1-s0 < .005 or y1-y0 < .005:
                return
            center = a + tangent*((s0+s1)*.5) + exterior*(depth*.44)
            center[1] = (y0+y1)*.5
            mesh[material].box(center, tangent, -exterior, (s1-s0, y1-y0, depth))

        if width < 1.25 or high-low < 1.8:
            panel('wall', 0., width, low, high)
            continue
        bay_count = max(1, round(width / (2.7 if style == 'curtain' else 3.4)))
        bay = width/bay_count
        floor_height = (high-low)/storeys
        pier = min(.35 if style == 'curtain' else .72, bay*.28)
        for floor in range(storeys):
            bottom, top = low+floor_height*floor, low+floor_height*(floor+1)
            storefront = floor == 0 and ground_floor
            sill = bottom + floor_height*(.12 if storefront else .25)
            header = top - floor_height*(.15 if storefront else .16)
            panel('wall', 0., width, bottom, sill)
            panel('wall', 0., width, header, top)
            for index in range(bay_count):
                left, right = bay*index, bay*(index+1)
                window_left, window_right = left+pier*.5, right-pier*.5
                panel('wall', left, window_left, sill, header)
                panel('wall', window_right, right, sill, header)
                glass = 'glass-dark' if (index*11+floor*7+edge*5) % 13 < 3 else 'glass'
                panel(glass, window_left, window_right, sill, header, -.055)
                bar('trim', window_left-.06, window_left+.03, sill, header, .075)
                bar('trim', window_right-.03, window_right+.06, sill, header, .075)
                divider = (window_left+window_right)*.5
                bar('trim', divider-.043, divider+.043, sill, header, .067)
                bar('lintel', window_left-.05, window_right+.05, sill-.085, sill+.03, .15)
                if storefront:
                    bar('trim', window_left, window_right, header-.08, header, .15)
            if storefront or (floor+1) % 4 == 0:
                bar('lintel', 0., width, top-.21, top-.025, .23 if storefront else .10)


def cook_block(feature, part, vertical_offset, origin, out):
    attr = feature['attributes']
    polygons, low, high = local_footprint(feature, origin, vertical_offset)
    if not all(polygon.is_valid for polygon in polygons):
        raise ValueError(f'invalid building footprint for {attr["BuildingID"]}')
    style = part['style']
    storeys = attr.get('Storeys') or round((high-low)/3.4)
    # Source administrative storeys sometimes count a podium as one record.
    # The façade rule uses a plausible floor pitch for such blocks.
    storeys = max(1, min(48, int(storeys if 2.1 < (high-low)/storeys < 5.2 else round((high-low)/3.5))))
    materials = material_set(out, style)
    mesh = defaultdict(Mesh)
    ground_floor = bool(part['street_level'])
    removal = []
    for polygon in polygons:
        for ring in [polygon.exterior, *polygon.interiors]:
            face_profile(list(ring.coords), low-(.22 if ground_floor else 0.), high, storeys, ground_floor, style, mesh)
        for triangle in get_parts(constrained_delaunay_triangles(polygon)):
            points = list(orient(triangle, -1.).exterior.coords)[:3]
            mesh['roof'].polygon([(x, high, z) for x, z in points], [(x*.18, z*.18) for x, z in points])
        # Keep podium and tower cutouts as one laterally registered envelope.
        removal.append(polygon)
    obj = f'mongkok-building-{attr["BuildingID"]}'
    path = out / f'{obj}.gltf'
    write_gltf(path, mesh, materials)
    return ({'id': obj, 'path': path.name, 'voxel_cell_m': part.get('voxel_cell_m', .55),
             'visual_surface_texels': True, 'visual_surface_fine_texels': True}, removal,
            {'object': obj, 'block_id': attr['BuildingID'], 'name': attr.get('BuildingNameEN'),
             'kind': attr.get('BuildingBlockType'), 'survey_base_m': attr['BaseHeight'],
             'survey_top_m': attr['TopHeight'], 'render_base_m': low, 'render_top_m': high,
             'source_storeys': attr.get('Storeys'), 'generated_storeys': storeys, 'facade_style': style})


def generate(plan_path, footprint_path, output):
    plan = json.loads(plan_path.read_text())
    document = json.loads(footprint_path.read_text())
    features = {feature['attributes']['BuildingID']: feature for feature in document['features']}
    if not plan['buildings']:
        raise ValueError('the building plan is empty')
    for part in plan['buildings']:
        if part['id'] not in features:
            raise ValueError(f'official building block {part["id"]} unavailable')
    output.mkdir(parents=True, exist_ok=False)
    Image.new('RGB', (4, 4), 'white').save(output / 'white.png')
    report, assets, removals = [], [], []
    for part in plan['buildings']:
        asset, footprint, receipt = cook_block(features[part['id']], part, plan['estimated_vertical_offset_m'],
                                               plan['hk1980_anchor_en'], output)
        assets.append(asset)
        report.append(receipt)
        removals.extend(footprint)
    footprint = unary_union(removals)
    cutouts = [{'polygon_xz_m': list(triangle.exterior.coords)[:3]}
               for part in get_parts(footprint) for triangle in get_parts(constrained_delaunay_triangles(part))]
    write_json(output / 'assets.json', {'anchor': plan['anchor'], 'assets': assets})
    write_json(output / 'integration.json', {'cutouts': cutouts})
    write_json(output / 'buildings.json', {
        'footprint_evidence': str(footprint_path.resolve()),
        'source': plan['building_data_url'],
        'official_individualised_model_catalog': OFFICIAL_BUILDINGS,
        'georeference': 'HK1980 local metric x/z at the supplied anchor. Vertical offset fit to aerial street level.',
        'estimated_vertical_offset_m': plan['estimated_vertical_offset_m'],
        'appearance': 'Procedural façades and CC0 Poly Haven plaster, with generated framing and glazing.',
        'buildings': report,
    })
    print(f'Generated {len(assets)} textured building blocks and {len(cutouts)} footprint cutouts')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('plan', type=Path)
    parser.add_argument('footprints', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    generate(args.plan, args.footprints, args.output)
