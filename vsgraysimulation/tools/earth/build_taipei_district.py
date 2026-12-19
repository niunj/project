#!/usr/bin/env python3
"""Cook a Taipei voxel district with fixed spatial ownership and immutable revisions."""
import argparse
from collections import Counter
import fcntl
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import re
import shutil
import tempfile
from time import perf_counter

import numpy as np
from pyproj import Transformer
import rasterio
from rasterio.windows import Window, from_bounds
from shapely import make_valid, union_all
from shapely.geometry import LineString, box

from build_taipei_detail import facade_materials, painted_crossings, street_views, subdivide_frontage
from build_taipei_street import (
    DRIVING, align_to_context, construct_street, inspection, materials, plant, street_masks,
)
from build_taipei_urban import (
    ATTRIBUTION, ECEF, GEOGRAPHIC, ROOT, UTM, WORLD, build_structures, data_layers, dump,
    ground_raster, local_frame, sample_raster, terrain_grid, write_building, write_raster,
)

SCHEMA = 'vsgraysim.voxel-district-build'
PHYSICAL_CELL_M = 2
DISPLAY_SUBDIVISIONS = 2
MAX_STATIC_OBJECTS = 244  # Leave 12 bounded-scene slots for runtime objects.
BACKGROUND = ROOT / 'config/earth/taipei-urban-context.map.json'


def json_bytes(document):
    return json.dumps(document, sort_keys=True, separators=(',', ':'), allow_nan=False).encode()


def digest(document):
    return sha256(json_bytes(document)).hexdigest()


def file_hash(path):
    result = sha256()
    with path.open('rb') as stream:
        while data := stream.read(1024*1024):
            result.update(data)
    return result.hexdigest()


def raster_hash(values, transform, kind):
    result = sha256(json_bytes([kind, values.shape, values.dtype.str, tuple(transform), UTM]))
    result.update(np.ascontiguousarray(values).data)
    return result.hexdigest()


def load_edits(path):
    if not path:
        return {}
    edits = json.loads(path.read_text())
    if (not isinstance(edits, dict) or set(edits) != {'version', 'road_width_m'}
            or type(edits['version']) is not int or edits['version'] != 1
            or not isinstance(edits['road_width_m'], dict)):
        raise ValueError('edits require version 1 and a road_width_m object')
    widths = edits['road_width_m']
    for identity, width in widths.items():
        if (not re.fullmatch(r'way-[0-9]+', identity)
                or type(width) not in (int, float) or not math.isfinite(width) or not 1. <= width <= 34.):
            raise ValueError(f'invalid road width edit for {identity}')
    return {key: float(value) for key, value in widths.items()}


def resolve_inputs(args):
    surfaces = {}
    if args.surface_textures:
        for name in ('asphalt', 'paving', 'grass', 'soil'):
            path = (args.surface_textures / f'{name}.jpg').resolve()
            if path.is_file():
                surfaces[name] = path
        if not surfaces:
            raise ValueError('no supported road/surface images in --surface-textures')
    dataset = args.data_root.resolve()
    raster_paths = {'dsm': dataset/'taipei-dsm30-ellipsoid.tif',
                    'imagery': dataset/'taipei-sentinel2-20240214-rgb10.tif'}
    files = {**raster_paths, 'osm': args.osm.resolve(), 'background_map': BACKGROUND,
             **{f'texture/{name}': path for name, path in surfaces.items()}}
    if args.dtm_ellipsoidal:
        files['dtm'] = args.dtm_ellipsoidal.resolve()
    sources = {name: {'path': str(path), 'sha256': file_hash(path)} for name, path in files.items()}
    compiler = {name: file_hash(Path(__file__).with_name(name)) for name in (
        'build_taipei_district.py', 'build_taipei_detail.py', 'build_taipei_street.py', 'build_taipei_urban.py'
    )}
    return raster_paths, surfaces, sources, digest(compiler)


class Products:
    def __init__(self, directory, previous_revision=None, previous_products=None):
        self.directory = directory
        self.previous_revision = previous_revision
        self.previous_products = previous_products or {}
        self.records = {}
        self.reused = []

    def put(self, path, key, write):
        relative = path.relative_to(self.directory).as_posix()
        if relative in self.records:
            raise ValueError(f'duplicate district product {relative}')
        before = self.previous_revision / relative if self.previous_revision else None
        if before and self.previous_products.get(relative) == key and before.is_file():
            os.link(before, path)
            self.reused.append(relative)
        else:
            write()
        self.records[relative] = key

    def mesh(self, path, footprint, low, high, facade, floor_pitch, compiler):
        key = digest(['building-mesh', compiler, footprint.wkb_hex, low, high, facade, floor_pitch])
        self.put(path, key, lambda: write_building(path, footprint, low, high, facade, floor_pitch))

    def tif(self, path, values, transform, kind):
        key = raster_hash(values, transform, kind)
        self.put(path, key, lambda: write_raster(path, values, transform))


def crop_window(coverage, center, source):
    longitude, latitude = center
    radians = np.radians(center)
    lon, lat = radians
    zero = np.array(ECEF.transform(longitude, latitude, 0.))
    east = np.array([-np.sin(lon), np.cos(lon), 0.])
    up = np.array([np.cos(lon)*np.cos(lat), np.sin(lon)*np.cos(lat), np.sin(lat)])
    south = np.cross(east, up)
    to_utm = Transformer.from_crs('EPSG:4978', UTM, always_xy=True)
    corners = [to_utm.transform(*(zero + east*x + south*z))[:2]
               for x in (coverage['min_x'], coverage['max_x'])
               for z in (coverage['min_z'], coverage['max_z'])]
    x, y = np.array(corners).T
    margin = max(5., 6. * source.transform.a)
    raw = from_bounds(min(x)-margin, min(y)-margin, max(x)+margin, max(y)+margin, source.transform)
    left, top = math.floor(raw.col_off), math.floor(raw.row_off)
    right, bottom = math.ceil(raw.col_off+raw.width), math.ceil(raw.row_off+raw.height)
    if left < 0 or top < 0 or right > source.width or bottom > source.height:
        raise ValueError('partition crop escaped the padded district source raster')
    return Window(left, top, right-left, bottom-top)


def tiles(args, directory, products, ground, ground_path, surface_path, ground_source, dsm,
          objects, road_inventory, local):
    count = args.span // args.tile
    half = args.span / 2.
    bottom = PHYSICAL_CELL_M*math.floor((min(float(ground.min()), float(dsm.min()))-16.)/PHYSICAL_CELL_M)
    tile_dir = directory/'tiles'
    tile_dir.mkdir()
    owners = {}
    cells = {}
    terrain = []

    def tile_key(east, south):
        column = max(0, min(count-1, math.floor((east + half) / args.tile)))
        row = max(0, min(count-1, math.floor((south + half) / args.tile)))
        return f'cell-{column:02d}-{row:02d}'

    for obj in objects:
        x, _, z = obj['position_m']
        owners.setdefault(tile_key(x, z), []).append(obj['id'])
    road_features = {}
    touched = {}
    for identity, road in sorted(road_inventory.items()):
        world, category, width, evidence = road
        xy = np.asarray(world.coords)
        xyz = local(xy[:, 0], xy[:, 1], np.zeros(len(xy)))
        road_features[identity] = {'class': category, 'width_m': width, 'width_source': evidence,
                                   'centerline_xz_m': xyz[:, (0, 2)].round(4).tolist()}
        # Shoulders and road grading can modify either side of the same cell boundary.
        touched[identity] = LineString(xyz[:, (0, 2)]).buffer(width*.5+10.)

    with rasterio.open(ground_path) as height_map, rasterio.open(surface_path) as color_map:
        for row in range(count):
            for column in range(count):
                key = f'cell-{column:02d}-{row:02d}'
                x, z = -half+column*args.tile, -half+row*args.tile
                coverage = {'min_x': x, 'max_x': x+args.tile, 'min_z': z, 'max_z': z+args.tile}
                bounds = [x, z, x+args.tile, z+args.tile]
                tile_area = box(*bounds)
                dependencies = [identity for identity, shape in touched.items() if shape.intersects(tile_area)]
                region = tile_dir / key
                region.mkdir()
                for kind, src in (('height', height_map), ('color', color_map)):
                    window = crop_window(coverage, args.center, src)
                    products.tif(region / (kind+'.tif'), src.read(window=window),
                                 src.window_transform(window), kind)
                mapping = json.loads(BACKGROUND.read_text())
                mapping['name'] = f'Taipei Nangang {key}'
                mapping['earth'].update({'provenance_assumed': args.dtm_ellipsoidal is None,
                                         'excavation_albedo_srgb': [116, 91, 70]})
                mapping['earth']['data_provenance'].update({
                    'street_grade': 'procedural grading, not surveyed',
                    'source_ground': ground_source, 'cartography': ATTRIBUTION,
                    'street_surfaces': 'generated over source Sentinel-2 imagery',
                    'street_surface_texel_m': args.texel, 'source_dsm_native_m': 30,
                })
                mapping['layers'] = [
                    {'type': 'GDALElevation', 'uri': 'height.tif'},
                    {'type': 'GDALImage', 'uri': 'color.tif'},
                ]
                map_path = region/'terrain.map.json'
                products.put(map_path, digest(mapping), lambda: dump(map_path, mapping))
                identifier = 'district-ground-'+key
                terrain.append({'id': identifier, 'role': 'terrain', 'native_voxel_surface': True,
                                'source': {'type': 'earth',
                                           'map': map_path.relative_to(directory).as_posix(),
                                           'mode': 'hd', 'voxel_surface': 'smooth', 'bottom_m': bottom,
                                           'cell_size_m': PHYSICAL_CELL_M,
                                           'hd_subdivisions': DISPLAY_SUBDIVISIONS,
                                           'earth': {'coverage': coverage,
                                                     'grid_size': args.tile//PHYSICAL_CELL_M*DISPLAY_SUBDIVISIONS+1,
                                                     'imagery_size': round(args.tile/args.texel), 'strict': True}}})
                cell_resources = {name: value for name, value in products.records.items()
                                  if name.startswith(f'tiles/{key}/')}
                member_ids = sorted(owners.get(key, ()))
                # A compiler revision invalidates memoization, while the
                # published cell revision follows the actual mesh contents.
                cell_resources.update({f'models/{member}.obj': file_hash(directory/f'models/{member}.obj')
                                       for member in member_ids if f'models/{member}.obj' in products.records})
                cells[key] = {'bounds_xz_m': bounds, 'terrain_id': identifier, 'objects': member_ids,
                              'road_dependencies': dependencies,
                              'content_sha256': digest([terrain[-1], cell_resources, member_ids,
                                                        {rid: road_features[rid] for rid in dependencies}])}
    return terrain, cells, road_features


def cook(args, directory, previous_revision, previous, raster_paths, surfaces, sources, compiler, edits, revision):
    started = perf_counter()
    dsm, image = raster_paths['dsm'], raster_paths['imagery']
    source_x, source_y = WORLD.transform(*args.center)
    local = local_frame(*args.center)
    half = args.span / 2.
    extent = (source_x-half-58, source_y-half-58, source_x+half+58, source_y+half+58)
    active = box(source_x-half-3, source_y-half-3, source_x+half+3, source_y+half+3)
    shape, transform = terrain_grid(extent, args.texel)
    road_inventory = {}
    buildings, parks, roads, skipped, bounds = data_layers(args.osm, road_overrides=edits,
                                                           road_inventory=road_inventory)
    if bounds is not None:
        for x in active.bounds[::2]:
            for y in active.bounds[1::2]:
                lon, lat = GEOGRAPHIC.transform(x, y)
                if not (float(bounds.get('minlon')) <= lon <= float(bounds.get('maxlon')) and
                        float(bounds.get('minlat')) <= lat <= float(bounds.get('maxlat'))):
                    raise ValueError('OSM extract does not cover the requested district')
    road_inventory = {key: road for key, road in road_inventory.items() if road[0].intersects(active)}
    if outside := set(edits) - set(road_inventory):
        raise ValueError(f'road width changes are outside the active district: {", ".join(sorted(outside))}')
    footprints = [make_valid(shape) for _, shape, _ in buildings if shape.intersects(active)]
    building_mask = union_all(footprints)
    greens = [make_valid(shape).intersection(active) for shape in parks if shape.intersects(active)]
    products = Products(directory, previous_revision if previous.get('compiler_sha256') == compiler else None,
                        previous.get('products'))
    with tempfile.TemporaryDirectory(dir=directory, prefix='raster-work-') as workspace:
        scratch = Path(workspace)
        _, _, ground_source, correction = ground_raster(dsm, args.dtm_ellipsoidal, extent, active, footprints,
                                                        scratch / 'ground-reference.tif')
        base, = sample_raster(scratch/'ground-reference.tif', shape, transform, [1])
        raw, = sample_raster(dsm, shape, transform, [1])
        ways, carriage, pavement, sidewalk, curb, paths, distances = street_masks(
            roads, active, building_mask, shape, transform)
        crosswalks, crossing_sources = painted_crossings(args.osm, ways, active, DRIVING) if args.detail else ([], [])
        ground = construct_street(base, pavement, sidewalk, distances, args.texel)
        transition = align_to_context(ground, transform, dsm, args.center, local,
                                      json.loads(BACKGROUND.read_text())['earth'], args.span)
        ground_path, surface_path = scratch/'ground.tif', scratch/'surface.tif'
        write_raster(ground_path, ground[None], transform)
        materials(image, transform, transition, ways, active, (pavement, sidewalk, curb, paths),
                  greens, building_mask, surfaces, surface_path, crosswalks=crosswalks, filtered_paint=args.detail)
        material_writer = {'write_materials': facade_materials} if args.detail else {}
        structures, buildings_report = build_structures(
            directory, buildings, active.buffer(-22.), ground, transform, ground_source, local,
            args.building_cell, args.max_buildings, skipped,
            write_mesh=lambda *mesh: products.mesh(*mesh, compiler), **material_writer)
        if not structures:
            raise ValueError('district has no compiled buildings')
        for building in structures:
            building['source']['source_atlas_tile_texels'] = args.atlas_tile
        trees = plant(directory, greens, carriage, building_mask, ground, transform, local, active,
                      args.max_trees, stable_ids=True, partitions=args.span//args.tile, canopy_detail=args.detail)
        for tree in trees:
            tree['source']['source_atlas_tile_texels'] = 4
        for obj in structures+trees:
            obj['native_voxel_surface'] = True
        terrain, cells, road_features = tiles(args, directory, products, ground, ground_path, surface_path,
                                              ground_source, raw, structures+trees, road_inventory, local)
        check = inspection(ways, pavement, sidewalk, building_mask, active, ground, transform, local, raw)
        # Use the same geography-derived camera for comparing both material presets.
        compiled = {record['osm_identity'] for record in buildings_report}
        street = street_views(ways, active, buildings, compiled, trees, ground, transform, local)
    p = check['road_point_m']
    for row in cells.values():
        x0, z0, x1, z1 = row['bounds_xz_m']
        if x0 <= p[0] < x1 and z0 <= p[2] < z1:
            check['terrain_id'] = row['terrain_id']
            break
    check['cameras'][-1] = {'name': 'overview', 'eye_m': [410., 430., 530.],
                           'target_m': [0., 40., 0.], 'fov_y': 50.}
    check['cameras'].append({'name': 'district-wide', 'eye_m': [725., 750., 775.],
                             'target_m': [0., 25., 0.], 'fov_y': 53.})
    check['cameras'] = street + check['cameras']
    dump(directory/'inspection.json', check)
    facade_subdivision = subdivide_frontage(directory, structures, check['cameras'][0], args.facade_subdivision)

    model_products = {path.relative_to(directory).as_posix(): file_hash(path)
                      for path in (directory/'models').iterdir()
                      if path.relative_to(directory).as_posix() not in products.records}
    for name, fingerprint in sorted(model_products.items()):
        path = directory/name
        staged = path.with_suffix(path.suffix+'.build')
        path.rename(staged)
        products.put(path, fingerprint, lambda: staged.rename(path))
        staged.unlink(missing_ok=True)
    for cell in cells.values():
        if any(item.startswith(('osm-', 'tree-')) for item in cell['objects']):
            cell['content_sha256'] = digest([cell['content_sha256'], model_products,
                                            [item for item in structures+trees if item['id'] in cell['objects']]])

    overview = next(camera for camera in check['cameras'] if camera['name'] == 'overview')
    topic = {'format': 'earth-scene-topic-v1', 'name': f'台北南港 · {args.span} m 体素街区',
             'scene': 'street.vscene.json', 'earth_map': str(BACKGROUND), 'paused': True,
             'equipment': {'format': 'voxel-equipment-v1', 'visual_only': True, 'equipment': []},
             'sky': {'show_atmosphere': True, 'time_scale': 1.},
             'clouds': {'cover': .22},
             'camera': {field: overview[field] for field in ('eye_m', 'target_m')}}
    dump(directory/'street.vtopic.json', topic)
    dump(directory/'street.vscene.json', {
        'format': 'voxel-scene-v1', 'fixed_step_seconds': .02,
        'geo_anchor': {'lat': args.center[1], 'lon': args.center[0], 'alt': 0.},
        'utc_origin': {'year': 2026, 'month': 9, 'day': 10, 'hours_utc': 2.},
        'loading': {'workers': args.workers, 'target_jobs': args.workers},
        'objects': terrain+structures+trees,
    })
    prior_cells = previous.get('cells', {})
    changed_cells = sorted(key for key, cell in cells.items()
                           if prior_cells.get(key, {}).get('content_sha256') != cell['content_sha256'])
    road_sources = Counter(evidence for _, category, _, evidence in ways if category in DRIVING)
    return {'schema': SCHEMA, 'version': 1, 'revision': revision, 'compiler_sha256': compiler,
            'span_m': args.span, 'tile_m': args.tile, 'center_lon_lat': args.center,
            'sources': sources, 'attribution': ATTRIBUTION, 'source_dsm_m': 30, 'source_imagery_m': 10,
            'vertical_datum': 'WGS84 ellipsoidal', 'ground_source': ground_source,
            'terrain_voxel_cell_m': PHYSICAL_CELL_M,
            'terrain_display_step_m': PHYSICAL_CELL_M/DISPLAY_SUBDIVISIONS,
            'terrain_texture_texel_m': args.texel, 'building_voxel_cell_m': args.building_cell,
            'building_atlas_tile_texels': args.atlas_tile,
            'ground_reference_max_correction_m': correction, 'buildings': buildings_report,
            'trees': len(trees), 'roads': road_features, 'drivable_way_width_sources': dict(road_sources),
            'detail_preset': args.detail, 'crossing_sources': crossing_sources,
            'facade_subdivision': args.facade_subdivision, 'refined_facades': facade_subdivision,
            'road_width_edits_m': edits, 'skipped': dict(skipped), 'cells': cells, 'changed_cells': changed_cells,
            'products': products.records, 'reused_products': sorted(products.reused), 'inspection': check,
            'assumptions': ['Road grades, sidewalks, curbs and markings are generated from ground-level ways.',
                            'Facades, vegetation and other near-ground material details are procedural.',
                            'Derived terrain samples retain the source DSM accuracy.'],
            'generation_seconds': round(perf_counter()-started, 3)}


def atomic_json(path, document):
    with tempfile.NamedTemporaryFile('w', prefix=f'.{path.name}-', dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            json.dump(document, stream, ensure_ascii=False, indent=2, allow_nan=False)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
            os.replace(temporary, path)
        finally:
            temporary.unlink(missing_ok=True)


def activate(output, path, manifest):
    topic = json.loads((path/'street.vtopic.json').read_text())
    relative = path.relative_to(output)
    topic['scene'] = (relative/'street.vscene.json').as_posix()
    atomic_json(output/'district-manifest.json', {
        'schema': SCHEMA, 'version': 1, 'revision': manifest['revision'],
        'scene': topic['scene'], 'recipe': (relative/'generation.json').as_posix(),
        'span_m': manifest['span_m'], 'tile_m': manifest['tile_m'],
        'cell_revisions': {name: item['content_sha256'] for name, item in manifest['cells'].items()},
    })
    # The topic is the runtime activation point. A stopped cook always
    # resolves to a fully written revision even if the report was published.
    atomic_json(output/'street.vtopic.json', topic)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--osm', type=Path, required=True, help='offline OpenStreetMap XML')
    parser.add_argument('--data-root', type=Path, default=os.environ.get('VSGRAYSIM_TAIPEI_DATA_ROOT'))
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--center', type=float, nargs=2, default=(121.6138, 25.0558), metavar=('LON', 'LAT'))
    parser.add_argument('--span', type=int, default=1000)
    parser.add_argument('--tile', type=int, default=250)
    parser.add_argument('--texel', type=float, default=.5)
    parser.add_argument('--max-buildings', type=int, default=164)
    parser.add_argument('--building-cell', type=float, default=1.5)
    parser.add_argument('--atlas-tile', type=int, choices=range(4, 11), default=6)
    parser.add_argument('--max-trees', type=int, default=64)
    parser.add_argument('--workers', type=int, default=4)
    parser.add_argument('--surface-textures', type=Path)
    parser.add_argument('--detail', action='store_true', help='filtered road markings and detailed facade and canopy assets')
    parser.add_argument('--facade-subdivision', type=int, choices=(1, 2, 4), default=1,
                        help='display-only subdivision of a bounded set of near-street facades')
    parser.add_argument('--dtm-ellipsoidal', type=Path)
    parser.add_argument('--edits', type=Path, help='version 1 JSON with road_width_m by OSM way ID')
    args = parser.parse_args()
    if (args.data_root is None or not 240 <= args.span <= 2000 or not 80 <= args.tile <= 480
            or args.tile % PHYSICAL_CELL_M or args.span % args.tile
            or not .30 <= args.texel <= 2. or args.span/args.texel > 3200
            or not 1 <= args.max_buildings <= 250 or not .5 <= args.building_cell <= 8.
            or not 0 <= args.max_trees <= 200 or not 1 <= args.workers <= 8
            or not (121.10 <= args.center[0] <= 122.44 and 24.51 <= args.center[1] <= 25.64)):
        parser.error('invalid Taipei coverage, tiling, raster sampling, building/tree budget or data root')
    if (args.span//args.tile)**2 + args.max_buildings + args.max_trees > MAX_STATIC_OBJECTS:
        parser.error('terrain, buildings and tree budgets exceed the available static object slots')

    output = args.out.resolve()
    output.mkdir(parents=True, exist_ok=True)
    revisions = output/'revisions'
    revisions.mkdir(exist_ok=True)
    with (output/'.build.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        inputs, surfaces, sources, compiler = resolve_inputs(args)
        edits = load_edits(args.edits)
        key = digest({'sources': sources, 'compiler': compiler, 'center': args.center,
                      'span': args.span, 'tile': args.tile, 'texel': args.texel,
                      'max_buildings': args.max_buildings, 'building_cell': args.building_cell,
                      'atlas_tile': args.atlas_tile,
                      'max_trees': args.max_trees, 'workers': args.workers, 'detail': args.detail,
                      'facade_subdivision': args.facade_subdivision, 'edits': edits})
        active = output/'district-manifest.json'
        previous_revision, previous = None, {}
        if active.is_file():
            pointer = json.loads(active.read_text())
            old_key = pointer.get('revision', '')
            if pointer.get('schema') != SCHEMA or not re.fullmatch(r'[a-f0-9]{64}', old_key):
                raise ValueError('invalid active district manifest')
            previous_revision = revisions/old_key
            previous = json.loads((previous_revision/'generation.json').read_text())
        target = revisions/key
        if (target/'generation.json').is_file():
            result = json.loads((target/'generation.json').read_text())
            topic = output/'street.vtopic.json'
            scene = json.loads(topic.read_text()).get('scene') if topic.is_file() else None
            if target != previous_revision or scene != f'revisions/{key}/street.vscene.json':
                activate(output, target, result)
            print(f'district revision {key[:12]} reused ({len(result["cells"])} cells)')
            return
        stage = Path(tempfile.mkdtemp(prefix='.cook-', dir=revisions))
        try:
            result = cook(args, stage, previous_revision, previous, inputs, surfaces, sources, compiler, edits, key)
            dump(stage/'generation.json', result)
            stage.rename(target)
            activate(output, target, result)
        finally:
            if stage.exists():
                shutil.rmtree(stage)
        print(f'{args.span} m district revision {key[:12]}: {len(result["cells"])} cells, '
              f'{len(result["buildings"])} buildings, {result["trees"]} trees, '
              f'{len(result["changed_cells"])} changed cells, {len(result["reused_products"])} reused products')


if __name__ == '__main__':
    main()
