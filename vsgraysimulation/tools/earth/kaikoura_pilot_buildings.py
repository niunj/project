#!/usr/bin/env python3
"""Compile LINZ roof outlines, classified LiDAR and coastal imagery into building assets."""

import argparse
from collections import Counter
from functools import lru_cache
from hashlib import sha256
import json
import math
from pathlib import Path

import laspy
import numpy as np
from PIL import Image
from pyproj import Transformer
import rasterio
from scipy.ndimage import map_coordinates
from shapely import constrained_delaunay_triangles, contains_xy, make_valid, orient_polygons
from shapely.geometry import LineString, Polygon, box, shape
from shapely.ops import split, transform

from kaikoura_facade import FacadeTrim, facade_atlas


OUTLINE_SOURCE = 'https://data.linz.govt.nz/layer/101290-nz-building-outlines/'
OUTLINE_SERVICE = ('https://services.arcgis.com/xdsHIIxuCWByZiCB/ArcGIS/rest/services/'
                   'LINZ_NZ_Building_Outlines/FeatureServer/0')
POINT_SOURCE = 'https://doi.org/10.5069/G9Z60M78'


def digest(path):
    checksum = sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024*1024), b''):
            checksum.update(chunk)
    return checksum.hexdigest()


class Chart:
    def __init__(self, directory, anchor):
        latitude, longitude, altitude, heading = anchor
        if heading != 0:
            raise ValueError('The coastal source chart must be east-up-south')
        with rasterio.open(directory/'terrain-ellipsoid.tif') as dataset:
            self.ground = dataset.read(1)
            self.transform = dataset.transform
            self.outline_coordinates = Transformer.from_crs(4326, dataset.crs, always_xy=True)
            self.lidar_coordinates = Transformer.from_crs(2193, dataset.crs, always_xy=True)
            self.to_lon_lat = Transformer.from_crs(dataset.crs, 4326, always_xy=True)
        self.mean_sea = None
        sea_reference = directory/'mean-sea-ellipsoid.tif'
        if sea_reference.is_file():
            with rasterio.open(sea_reference) as dataset:
                if dataset.transform != self.transform or dataset.shape != self.ground.shape:
                    raise ValueError('Coastal terrain and vertical reference rasters differ')
                self.mean_sea = dataset.read(1)
        self.from_geodetic = Transformer.from_crs(4979, 4978, always_xy=True)
        self.ecef = np.array(self.from_geodetic.transform(longitude, latitude, altitude))
        lat, lon = np.deg2rad((latitude, longitude))
        self.up = np.array([np.cos(lat)*np.cos(lon), np.cos(lat)*np.sin(lon), np.sin(lat)])

    def sample(self, array, x, north):
        col, row = (~self.transform)*(x, north)
        return map_coordinates(array, [row-.5, col-.5], order=1, mode='constant', cval=np.nan)

    def local_height(self, x, north, ellipsoid):
        lon, lat = self.to_lon_lat.transform(x, north)
        ecef = np.array(self.from_geodetic.transform(lon, lat, ellipsoid)).T
        return (ecef-self.ecef) @ self.up

    def ground_at(self, x, north):
        return self.local_height(x, north, self.sample(self.ground, x, north))


def read_measurements(paths, chart, bounds, sea_level):
    if chart.mean_sea is None:
        raise ValueError('Orthometric point-cloud fitting requires a coastal vertical-reference raster')
    x0, z0, x1, z1 = bounds
    points = []
    for path in paths:
        cloud = laspy.read(path)
        crs = cloud.header.parse_crs()
        if crs is None or [axis.to_epsg() for axis in crs.sub_crs_list] != [2193, 7839]:
            raise ValueError(f'Expected NZTM2000 and NZVD2016 metres in {path}')
        classification = np.asarray(cloud.classification)
        available = ~np.asarray(cloud.withheld, dtype=bool)
        available &= (classification == 6) | ((classification == 1) & (cloud.return_number == 1))
        x, north = chart.lidar_coordinates.transform(np.asarray(cloud.x)[available], np.asarray(cloud.y)[available])
        in_site = (x >= x0-30.) & (x <= x1+30.) & (north >= -z1-30.) & (north <= -z0+30.)
        x, north = x[in_site], north[in_site]
        level = np.asarray(cloud.z)[available][in_site]
        height = chart.local_height(x, north, level + chart.sample(chart.mean_sea, x, north)-sea_level)
        points.append(np.column_stack((x, north, height, classification[available][in_site])))
    return np.concatenate(points)


def roof_samples(points, polygon, chart):
    interior = polygon.buffer(-.25)
    if interior.is_empty:
        return np.empty((0, 4)), 'no interior roof support'
    min_x, min_north, max_x, max_north = interior.bounds
    x, north = points[:, :2].T
    inside = (x >= min_x) & (x <= max_x) & (north >= min_north) & (north <= max_north)
    candidates = points[inside]
    candidates = candidates[contains_xy(interior, *candidates[:, :2].T)]
    if len(candidates):
        above_ground = candidates[:, 2]-chart.ground_at(*candidates[:, :2].T)
        candidates = candidates[(above_ground >= 1.65) & (above_ground <= 17.)]
    surveyed = candidates[candidates[:, 3] == 6]
    required = max(15, math.ceil(polygon.area*.28))
    if len(surveyed) >= required:
        return surveyed, '2022 classified building returns (LAS class 6)'
    if len(candidates) >= required:
        return candidates, '2022 roof-elevation returns within official outline (classes 6 and 1 first returns)'
    return surveyed, 'insufficient LiDAR roof support'


def design(points, axis=None, hinge=0.):
    vector = [np.ones(len(points)), points[:, 0], points[:, 1]]
    if axis is not None:
        vector.append(np.abs(points @ axis-hinge))
    return np.column_stack(vector)


def robust_fit(matrix, height):
    fit = np.linalg.lstsq(matrix, height, rcond=None)[0]
    for _ in range(3):
        error = np.abs(matrix @ fit-height)
        weight = np.sqrt(np.minimum(1., .26/np.maximum(error, .0001)))
        fit = np.linalg.lstsq(matrix*weight[:, None], height*weight, rcond=None)[0]
    return fit


def fit_roof(polygon, samples):
    centre = np.array(polygon.centroid.coords[0])
    local = samples[:, :2]-centre
    order = np.lexsort((samples[:, 1], samples[:, 0]))
    review = order[::5]
    train = np.setdiff1d(order, review)
    height = samples[:, 2]

    def trial(axis=None, hinge=0.):
        matrix = design(local, axis, hinge)
        fit = robust_fit(matrix[train], height[train])
        error = np.abs(matrix[review] @ fit-height[review])
        return fit, float(np.median(error)), float(np.percentile(error, 90))

    _, median, p90 = trial()
    choice = (median+.35*p90, None, 0.)
    rectangle = np.array(polygon.minimum_rotated_rectangle.exterior.coords)
    for side in np.diff(rectangle, axis=0)[:2]:
        axis = side/np.linalg.norm(side)
        projection = local @ axis
        for hinge in np.percentile(projection, [26., 38., 50., 62., 74.]):
            fit, candidate_median, candidate_p90 = trial(axis, hinge)
            slope = fit[1:3] @ axis
            if not -.95 <= fit[3] <= -.10 or abs(slope) > .80*abs(fit[3]):
                continue
            score = candidate_median+.35*candidate_p90+.035
            if score < choice[0]:
                choice = (score, axis, hinge)
    _, axis, hinge = choice
    _, median, p90 = trial(axis, hinge)
    if np.min(np.ptp(samples[:, :2], axis=0)) < 1.6:
        raise ValueError('LiDAR points do not span the roof')
    if median > .56 or p90 > 1.45:
        raise ValueError(f'complex roof requires additional fitting (holdout error p90 {p90:.2f} m)')
    fit = robust_fit(design(local, axis, hinge), height)
    if np.linalg.norm(fit[1:3]) > .95:
        raise ValueError('fitted slope exceeds roof plausibility bound')

    def elevation(coordinates):
        return design(np.atleast_2d(coordinates)-centre, axis, hinge) @ fit

    pieces = [polygon]
    if axis is not None:
        ridge = centre + axis*hinge
        along = np.array([-axis[1], axis[0]]) * (polygon.length+1.)
        pieces = list(split(polygon, LineString([ridge-along, ridge+along])).geoms)
    return pieces, elevation, {'model': 'two measured roof slopes' if axis is not None else 'one measured roof plane',
        'validation_points': len(review), 'holdout_median_m': round(median, 4), 'holdout_p90_m': round(p90, 4)}


@lru_cache(maxsize=4)
def read_photo(path):
    with Image.open(path) as image:
        return np.asarray(image.convert('RGB'))


def roof_photo(directory, tiles, polygon, destination, texel=.05):
    west, south, east, north = polygon.bounds
    margin = .35
    west, south, east, north = west-margin, south-margin, east+margin, north+margin
    cols, rows = math.ceil((east-west)/texel), math.ceil((north-south)/texel)
    east, north = west+cols*texel, south+rows*texel
    x = west+(np.arange(cols)+.5)*texel
    n = north-(np.arange(rows)+.5)*texel
    rgb = np.zeros((rows, cols, 3), dtype=np.uint8)
    valid = np.zeros((rows, cols), dtype=bool)
    for tile in tiles:
        bounds = tile['coverage']
        min_x, max_x = bounds['min_x'], bounds['max_x']
        min_z, max_z = bounds['min_z'], bounds['max_z']
        col = np.flatnonzero((x >= min_x) & (x < max_x))
        row = np.flatnonzero((-n >= min_z) & (-n < max_z))
        if not len(col) or not len(row):
            continue
        source = read_photo(directory/(tile['id']+'.png'))
        ci = np.minimum(source.shape[1]-1, ((x[col]-min_x)/(max_x-min_x)*source.shape[1]).astype(int))
        ri = np.minimum(source.shape[0]-1, ((-n[row]-min_z)/(max_z-min_z)*source.shape[0]).astype(int))
        rgb[np.ix_(row, col)] = source[np.ix_(ri, ci)]
        valid[np.ix_(row, col)] = True
    if not valid.all():
        raise ValueError('orthophoto page coverage is incomplete')
    Image.fromarray(rgb).save(destination, compress_level=3)

    def uv(x, y):
        return (x-west)/(east-west), (y-south)/(north-south)

    sparse_x, sparse_north = np.meshgrid(x[::4], n[::4])
    inside = contains_xy(polygon, sparse_x, sparse_north)
    roof_colour = np.median(rgb[::4,::4][inside], axis=0)
    return uv, roof_colour


def compile_mesh(path, pieces, elevation, foundation, origin, uv, facade):
    planar_vertices = []
    keys = {}
    roof = []
    x, north = origin

    def index(coord):
        key = tuple(round(k, 6) for k in coord)
        if key not in keys:
            keys[key] = len(planar_vertices)
            planar_vertices.append(key)
        return keys[key]

    for part in pieces:
        for triangle in orient_polygons(constrained_delaunay_triangles(part)).geoms:
            if triangle.area > 1.e-7:
                roof.append(tuple(index(coordinate) for coordinate in list(triangle.exterior.coords)[:3]))
    if not roof:
        raise ValueError('empty triangulated roof')
    heights = elevation(planar_vertices)
    if min(heights) < foundation+1.3:
        raise ValueError('roof intersects the foundation')
    count = len(planar_vertices)
    vertices = [(p[0]-x, float(h-foundation), north-p[1]) for p, h in zip(planar_vertices, heights)]
    vertices.extend([(u, 0., v) for u, _, v in vertices[:count]])
    edges = Counter(tuple(sorted(edge)) for a, b, c in roof for edge in ((a,b), (b,c), (c,a)))
    boundary = [(a,b) for face in roof for a,b in zip(face, face[1:]+face[:1])
                if edges[tuple(sorted((a,b)))] == 1]
    walls = [triangle for a,b in boundary for triangle in ((b,a,a+count),(b,a+count,b+count))]
    base = [(c+count,b+count,a+count) for a,b,c in roof]
    all_faces = roof+base+walls
    edge_uses = Counter(tuple(sorted(edge)) for a,b,c in all_faces for edge in ((a,b), (b,c), (c,a)))
    if any(value != 2 for value in edge_uses.values()):
        raise ValueError('roof and foundation did not form a closed shell')
    facade_coordinates, facade_report = facade(vertices[:count], planar_vertices, boundary) if facade else ({},{})
    with path.open('w') as mesh:
        print(f'mtllib {path.stem}.mtl\ns off', file=mesh)
        for px, py, pz in vertices:
            print(f'v {px:.6f} {py:.6f} {pz:.6f}', file=mesh)
        for point in planar_vertices:
            u, v = uv(*point)
            print(f'vt {u:.8f} {v:.8f}', file=mesh)
        for edge in boundary:
            for u, v in facade_coordinates.get(edge, ()):
                print(f'vt {u:.8f} {v:.8f}', file=mesh)
        print('usemtl roof', file=mesh)
        for a,b,c in roof:
            indices = np.array([a,b,c])+1
            face = np.array(vertices)[indices-1]
            if np.cross(face[1]-face[0], face[2]-face[0])[1] <= 0.:
                raise ValueError('roof triangle winding is not up-facing')
            print('f '+' '.join(f'{i}/{i}' for i in indices), file=mesh)
        print('usemtl foundation', file=mesh)
        for face in base:
            print('f '+' '.join(str(i+1) for i in face), file=mesh)
        print('usemtl facade', file=mesh)
        for i,(a,b) in enumerate(boundary):
            corners = b,a,a+count,b+count
            base_uv = count+4*i+1
            for triangle in ((0,1,2),(0,2,3)):
                face = (f'{corners[j]+1}/{base_uv+j}' if facade else str(corners[j]+1) for j in triangle)
                print('f '+' '.join(face), file=mesh)
    return float(max(heights)), len(all_faces), facade_report


def cook(args):
    metadata = json.loads((args.coast/'provenance.json').read_text())
    outlines = json.loads(args.outlines.read_text())
    if outlines.get('type') != 'FeatureCollection' or not outlines.get('features'):
        raise ValueError('Expected a nonempty LINZ GeoJSON FeatureCollection in EPSG:4326')
    if args.bounds[0] >= args.bounds[2] or args.bounds[1] >= args.bounds[3]:
        raise ValueError('Invalid pilot bounds')
    x0,z0,x1,z1 = args.bounds
    plot = box(x0,-z1,x1,-z0)
    chart = Chart(args.coast, metadata['anchor'])
    points = read_measurements(args.lidar, chart, args.bounds, args.sea_level)
    facade_route = None
    trim = FacadeTrim()
    trim_count = 0
    if args.near_road_route:
        if not args.facades:
            raise ValueError('Near-road trim requires facade UVs')
        route = np.loadtxt(args.near_road_route, ndmin=2)
        if route.shape[1] != 7 or len(route) < 2 or not np.isfinite(route).all():
            raise ValueError('Expected a route with time, eye XYZ, and target XYZ')
        facade_route = LineString(route[:,[1,3]]*np.array([1.,-1.]))
    args.output.mkdir(parents=True, exist_ok=True)
    objects, skipped = [], []
    materials = [(0.58,0.54,0.49), (0.65,0.63,0.58), (0.48,0.49,0.46), (0.72,0.70,0.63)]
    for feature in sorted(outlines['features'], key=lambda item: int(item['properties']['building_id'])):
        props = feature['properties']
        source_id = int(props['building_id'])
        outline = make_valid(transform(chart.outline_coordinates.transform, shape(feature['geometry'])))
        if not plot.covers(outline.centroid):
            continue
        if outline.is_empty or not isinstance(outline, Polygon) or not plot.buffer(25.).covers(outline):
            skipped.append({'building_id':source_id, 'reason':'unsupported or incomplete roof outline'})
            continue
        identifier = f'linz-building-{source_id}'
        files = {suffix: args.output/f'{identifier}.{suffix}' for suffix in ('obj','mtl','png')}
        if args.facades:
            files['facade'] = args.output/f'{identifier}-facade.png'
        try:
            samples, evidence = roof_samples(points, outline, chart)
            if evidence.startswith('insufficient') or len(samples) < 15:
                raise ValueError(f'{evidence}, {len(samples)} retained')
            pieces, elevation, fitting = fit_roof(outline, samples)
            centre = outline.centroid.coords[0]
            footing = np.array(outline.exterior.segmentize(1.).coords)
            ground = chart.ground_at(*footing.T)
            if not np.isfinite(ground).all() or np.ptp(ground) > 7.:
                raise ValueError('invalid or excessive foundation relief')
            bottom = float(np.min(ground)-.30)
            uv, roof_colour = roof_photo(args.coast, metadata['tiles'], outline, files['png'])
            add_trim = facade_route is not None and outline.distance(facade_route) < 60.
            trim.origin = np.array([centre[0],bottom,-centre[1]])

            def facade(vertices, points, edges):
                floor = chart.ground_at(*np.array(points).T)-bottom
                return facade_atlas(files['facade'], vertices, edges, floor, roof_colour, source_id,
                                    trim if add_trim else None)

            top, triangle_count, facade_report = compile_mesh(
                files['obj'], pieces, elevation, bottom, centre, uv, facade if args.facades else None)
            red,green,blue = (1.,1.,1.) if args.facades else materials[source_id % len(materials)]
            facade_map = f'map_Kd {files["facade"].name}\n' if args.facades else ''
            files['mtl'].write_text(
                f'newmtl roof\nKd 1 1 1\nKs 0.025 0.025 0.025\nNs 34\nmap_Kd {files["png"].name}\n\n'
                f'newmtl facade\nKd {red} {green} {blue}\nKs 0.02 0.02 0.02\nNs 20\n{facade_map}\n'
                'newmtl foundation\nKd 0.42 0.43 0.41\nKs 0.015 0.015 0.015\nNs 16\n')
        except ValueError as error:
            for path in files.values():
                path.unlink(missing_ok=True)
            skipped.append({'building_id':source_id, 'reason':str(error)})
            continue
        if add_trim:
            trim_count += 1
            facade_report['visual_trim'] = True
        objects.append({'id':identifier, 'position_m':[centre[0], bottom, -centre[1]], 'obj':files['obj'].name,
            'voxel_size_m':.45, 'building_id':source_id, 'outline_source':props.get('capture_source_name'),
            'roof_elevation_source':evidence, 'roof_points':len(samples), 'roof_triangles_with_walls':triangle_count,
            'class_6_samples':int(np.count_nonzero(samples[:, 3] == 6)), 'footprint_area_m2':round(outline.area, 3),
            'vertical_extent_m':[round(bottom, 3), round(top, 3)], 'roof_fit':fitting,
            **({'facade':facade_report} if args.facades else {}),
            'artifacts':{suffix:digest(path) for suffix,path in files.items()}})
    if not objects:
        raise ValueError(f'No supported building bodies in pilot bounds: {skipped}')
    trim_report = None
    if trim.surfaces:
        detail_path = args.output/'facade-trim.obj'
        trim.save(detail_path)
        display_manifest = args.output/'facade-display.json'
        display_manifest.write_text(json.dumps({'format':'vsgraysim-display-assets-v1',
            'anchor':metadata['anchor'], 'assets':[{'id':'kaikoura-facade-trim','path':detail_path.name}]},
            indent=2)+'\n')
        trim_report = {'building_count':trim_count, 'band_count':len(trim.surfaces),
                       'display_manifest':display_manifest.name,
                       'mesh_sha256':digest(detail_path), 'route_sha256':digest(args.near_road_route),
                       'limitations':'Fascia and sill projection are inferred display detail with no physics occupancy.'}
    receipt = {'schema':'kaikoura-pilot-buildings-v1', 'chart':'local east, up, south metres',
        'bounds_xz_m':args.bounds, 'geo_anchor':metadata['anchor'], 'objects':objects, 'skipped':skipped,
        **({'visual_trim':trim_report} if trim_report else {}),
        'source':{
            'outlines':{'url':OUTLINE_SOURCE, 'api':OUTLINE_SERVICE, 'file':args.outlines.name,
                        'sha256':digest(args.outlines)},
            'lidar':{'url':POINT_SOURCE, 'files':{path.name:digest(path) for path in args.lidar}},
            'terrain':{'file':'terrain-ellipsoid.tif', 'sha256':digest(args.coast/'terrain-ellipsoid.tif')},
            'roof_imagery':'Kaikōura 0.05m Urban Aerial Photos (2023), reprojected orthophoto',
            'license':'CC BY 4.0, Toitū Te Whenua Land Information New Zealand and Environment Canterbury',
            'lidar_attribution':'Copyright in the underlying dataset from which this work has been derived is '
                                'owned by Environment Canterbury Regional Council'},
        'limitations':{'facades':('Inferred cladding, trim and painted opaque windows/doors. No surveyed facade or openings. '
                                  'Wall positions inferred from observed roof outline.' if args.facades else
                                  'Generated neutral materials, exterior wall plan inferred from observed roof outline'),
            'roof':'Measured points were fitted; the output is not measured roof construction or interior geometry',
            'foundation':'Bottom embeds 0.30 m below the lowest sampled bare-earth perimeter',
            'vintage':'LiDAR and nominated outlines 2022; roof photography 2023. Fit and visible texture may disagree where sites changed.'}}
    (args.output/'provenance.json').write_text(json.dumps(receipt,ensure_ascii=False,allow_nan=False,indent=2)+'\n')
    print(f'{len(objects)} LiDAR-supported building assets; {len(skipped)} rejected outlines')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--coast', type=Path, required=True)
    parser.add_argument('--outlines', type=Path, required=True)
    parser.add_argument('--lidar', type=Path, action='append', required=True)
    parser.add_argument('--bounds', type=float, nargs=4, metavar=('MIN_X','MIN_Z','MAX_X','MAX_Z'), required=True)
    parser.add_argument('--sea-level', type=float, default=-.4, help='Mean sea reference in NZVD2016 metres.')
    parser.add_argument('--facades', action='store_true', help='Bake inferred cladding and openings into wall colour atlases.')
    parser.add_argument('--near-road-route', type=Path,
                        help='Produce separate display-only fascia and sill geometry within 60 m of this route.')
    parser.add_argument('--output', type=Path, required=True)
    cook(parser.parse_args())


if __name__ == '__main__':
    main()
