"""Optional procedural facade materials and OSM crossing details for Taipei districts."""
import math
import xml.etree.ElementTree as ET

import numpy as np
from PIL import Image, ImageDraw
from shapely import STRtree, make_valid
from shapely.geometry import LineString, Point, Polygon, box

from build_taipei_street import DRIVING, MAJOR, interpolate
from build_taipei_urban import WALLS, WORLD, tags


def facade_materials(directory):
    """Generate reusable opaque materials while keeping geometry and surveyed footprints intact."""
    colors = {**WALLS, 'roof': (110, 114, 112), 'foundation': (100, 98, 92)}
    roughness = {'glass': .26, 'masonry': .71, 'concrete': .76, 'stone': .66,
                 'roof': .83, 'foundation': .85}
    palette = {'glass': (52, 79, 93), 'masonry': (53, 63, 63), 'concrete': (50, 64, 69),
               'stone': (57, 67, 70)}
    rng = np.random.default_rng(417)
    materials = []
    for name, color in colors.items():
        size = 128
        v, u = np.indices((size, size))
        grain = rng.normal(0, 2.25, (size, size))
        deposits = 3.0*np.sin(.12*u+.057*v) + 2.0*np.sin(.047*u-.13*v)
        tile = np.clip(np.array(color) + (grain+deposits)[..., None], 0, 255).astype(np.uint8)
        image = Image.fromarray(tile)
        draw = ImageDraw.Draw(image)
        if name in WALLS:
            left, right, top, bottom = (10, 118, 12, 105) if name == 'glass' else (23, 105, 20, 91)
            if name == 'masonry':
                for row in range(9, 128, 18):
                    draw.line((0, row, 127, row), fill=(128, 118, 113))
                    for column in range((row//18)%2*23, 128, 46):
                        draw.line((column, row, column, min(row+18, 127)), fill=(146, 131, 123))
            edge = tuple(round(c*.64) for c in color)
            sash = tuple(round(c*.79) for c in color)
            reveal = tuple(min(255, round(c*1.11)) for c in color)
            draw.rectangle((left-4, top-4, right+4, bottom+4), fill=edge)
            glass = palette[name]
            for y in range(top, bottom+1):
                t = (y-top)/(bottom-top)
                blend = 1.17-.25*t + .07*math.sin(t*7.6)
                shade = tuple(round(c*blend) for c in glass)
                draw.line((left, y, right, y), fill=shade)
            draw.line((left, top, right, top), fill=sash, width=4)
            draw.line((left, top, left, bottom), fill=sash, width=3)
            draw.line((64, top, 64, bottom), fill=sash, width=4)
            draw.line((left, bottom, right, bottom), fill=sash, width=4)
            draw.line((left-4, bottom+6, right+6, bottom+6), fill=reveal, width=3)
            for y in range(top+9, bottom-12, 19):
                shade = tuple(min(255, round(c*1.14)) for c in glass)
                draw.line((left+6, y, 60, y+3), fill=shade)
        elif name == 'roof':
            for coordinate in (0, 64):
                draw.line((0, coordinate, 127, coordinate), fill=(83, 85, 83), width=2)
                draw.line((coordinate, 0, coordinate, 127), fill=(83, 85, 83), width=2)
        image.save(directory/f'{name}.png')
        materials.append(f'newmtl {name}\nKd 1 1 1\nPr {roughness[name]}\nPm 0\nmap_Kd {name}.png\n')
    (directory/'district.mtl').write_text('\n'.join(materials))


def painted_crossings(osm, ways, area, drivable=DRIVING):
    """Locate crossing marks from mapped nodes and infer their paint geometry."""
    shapes, provenance = [], []
    carriage = [(line, width) for line, category, width, _ in ways if category in drivable]
    if not carriage:
        return shapes, provenance
    for node in ET.parse(osm).getroot().findall('node'):
        tag = tags(node)
        if (tag.get('highway') != 'crossing'
                or tag.get('crossing') in ('no', 'unmarked')
                or tag.get('crossing:markings') == 'no'):
            continue
        east, north = WORLD.transform(float(node.attrib['lon']), float(node.attrib['lat']))
        point = Point(east, north)
        if not area.covers(point):
            continue
        line, width = min(carriage, key=lambda item: item[0].distance(point))
        if width < 4. or line.distance(point) > min(2.5, width*.25):
            continue
        offset = line.project(point)
        center = np.array(line.interpolate(offset).coords[0])
        lo, hi = max(0., offset-1.5), min(line.length, offset+1.5)
        heading = np.array(line.interpolate(hi).coords[0])-np.array(line.interpolate(lo).coords[0])
        length = np.linalg.norm(heading)
        if length < .1:
            continue
        direction = heading/length
        across = np.array([-direction[1], direction[0]])
        extent = max(1.3, width*.5-.55)
        for mark in np.arange(-extent+.40, extent-.28, .77):
            stripes = [center+direction*x+across*(mark+y) for x,y in
                       ((-1.7,-.23), (1.7,-.23), (1.7,.23), (-1.7,.23))]
            shapes.append(Polygon(stripes).intersection(area))
        provenance.append({'id': 'node-'+node.attrib['id'], 'source': 'osm_crossing_node',
                           'paint': 'generated geometry, stripe dimensions inferred'})
    return shapes, provenance


def street_views(ways, area, buildings, compiled, trees, ground, transform, local):
    """Pick driver-height views using actual compiled frontage and vegetation."""
    frontage = [make_valid(shape) for identity, shape, _ in buildings if identity in compiled]
    if not frontage:
        return []
    frontage_tree = STRtree(frontage)
    tree_points = [Point(item['position_m'][0], item['position_m'][2]) for item in trees]
    roads = [line for line, kind, _, _ in ways if kind in DRIVING]
    roads_tree = STRtree(roads)
    best_frontage, best_greenery = None, None
    for line, kind, width, _ in ways:
        if kind not in MAJOR or width < 5.5:
            continue
        visible = line.intersection(area.buffer(-75.))
        parts = [visible] if visible.geom_type == 'LineString' else getattr(visible, 'geoms', ())
        for part in parts:
            if part.geom_type != 'LineString' or part.length < 42.:
                continue
            for offset in np.arange(16., part.length-16., 11.):
                midpoint = np.asarray(part.interpolate(offset).coords[0])
                start = np.asarray(part.interpolate(offset-8.).coords[0])
                end = np.asarray(part.interpolate(offset+8.).coords[0])
                tangent = end-start
                heading = tangent/max(np.linalg.norm(tangent), .01)
                for travel in (-1, 1):
                    forward = heading*travel
                    left = np.array([-forward[1], forward[0]])
                    eye_xy = midpoint-left*min(2.2, width*.24)
                    target_xy = midpoint+forward*58.
                    guide = LineString([eye_xy, target_xy])
                    if frontage_tree.query(guide.buffer(1.25), predicate='intersects').size:
                        continue
                    sides = [0., 0.]
                    for index in frontage_tree.query(guide.buffer(31.), predicate='intersects'):
                        facade = frontage[index]
                        delta = np.asarray(facade.centroid.coords[0])-eye_xy
                        along = delta@forward
                        if along < -4. or along > 79.:
                            continue
                        side = int(delta@left > 0.)
                        sides[side] += min(facade.area**.5, 24.)/(facade.distance(guide)+10.)
                    if min(sides) <= .1:
                        continue
                    height = float(interpolate(ground, transform, *eye_xy))
                    target_height = float(interpolate(ground, transform, *target_xy))
                    if abs(target_height-height) > 6.:
                        continue
                    eye = local(*eye_xy, height+2.25)
                    target = local(*target_xy, target_height+5.)
                    local_guide = LineString([eye[[0, 2]], target[[0, 2]]])
                    visible_trees = sum(local_guide.distance(tree) < 24.
                                        and local_guide.project(tree) > 3.
                                        for tree in tree_points)
                    side_streets = sum(roads[index] is not line
                                       for index in roads_tree.query(guide.buffer(2.8), predicate='intersects'))
                    score = sum(sides)+1.65*min(sides)+.6*min(side_streets, 3)
                    if best_frontage is None or score > best_frontage[0]:
                        best_frontage = (score, eye, target, visible_trees)
                    tree_score = score+1.65*min(visible_trees, 5)
                    if visible_trees and (best_greenery is None or tree_score > best_greenery[0]):
                        best_greenery = (tree_score, eye, target, visible_trees)
    result = []
    for name, best in [('street-frontage', best_frontage), ('street-greenery', best_greenery)]:
        if best is not None:
            _, eye, target, visible_trees = best
            result.append({'name': name, 'eye_m': eye.tolist(), 'target_m': target.tolist(),
                           'fov_y': 49., 'trees_within_24m_of_sightline': visible_trees})
    return result


def subdivide_frontage(directory, structures, camera, factor):
    """Bound near-camera display detail without changing the physical model."""
    if factor == 1:
        return []
    eye = np.asarray(camera['eye_m'])[[0, 2]]
    forward = np.asarray(camera['target_m'])[[0, 2]]-eye
    forward /= np.linalg.norm(forward)
    lateral = np.array([-forward[1], forward[0]])
    reach = 72.
    half_width = reach*math.tan(math.radians(camera['fov_y']*.5))*16./9.
    frustum = Polygon((eye, eye+forward*reach+lateral*half_width, eye+forward*reach-lateral*half_width))
    candidates = []
    for building in structures:
        source = building['source']
        points = np.asarray([tuple(map(float, line.split()[1:4]))
                             for line in (directory/source['path']).read_text().splitlines()
                             if line.startswith('v ')])
        minimum, maximum = points.min(axis=0), points.max(axis=0)
        position = np.asarray(building['position_m'])[[0, 2]]
        bounds = box(*(position+minimum[[0, 2]]), *(position+maximum[[0, 2]]))
        distance = bounds.distance(Point(*eye))
        if distance > 52. or not frustum.intersects(bounds):
            continue
        physical = [math.ceil((extent+.04)/source['voxel_size_m']) for extent in maximum-minimum]
        # Each native 8³ brick has a 24-byte base record per cell and can
        # carry a coverage record and three extra pairs of records per cell.
        # Charge every brick of the bounding box, including the empty ones.
        bricks = math.prod((dimension*factor+7)//8 for dimension in physical)
        upper_bound = bricks*8*512*24
        side = int((position-eye)@lateral > 0.)
        candidates.append((distance, building['id'], side, building, upper_bound, physical))

    remaining = 64*1024*1024
    per_side = [0, 0]
    result = []
    for distance, identity, side, building, upper_bound, physical in sorted(candidates):
        if upper_bound > remaining or per_side[side] == 3:
            continue
        building['visual_voxel_subdivision'] = factor
        remaining -= upper_bound
        per_side[side] += 1
        result.append({'id': identity, 'distance_m': round(distance, 2), 'physical_grid': physical,
                       'display_cell_m': building['source']['voxel_size_m']/factor,
                       'worst_case_page_bytes': upper_bound})
    return result
