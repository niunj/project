"""Classify georeferenced terrain evidence before building display or physics objects."""

from dataclasses import dataclass
from hashlib import sha256
import math

import numpy as np
from pyproj import Transformer
from rasterio.features import shapes
from scipy.ndimage import binary_closing, binary_opening, gaussian_filter, maximum_filter, minimum_filter
from shapely import contains_xy, union_all
from shapely.geometry import mapping, shape
from shapely.ops import transform

from build_terrain_region import read
from kaikoura_pilot_roads import scene_rgb
from prepare_coastal_terrain import dump, write_tiff
from terrain_detail_features import mask_geometries, parts


@dataclass
class TerrainEvidence:
    rgb: np.ndarray
    green: np.ndarray
    slope: np.ndarray
    land: np.ndarray
    height: np.ndarray | None

    @classmethod
    def load(cls, chart, terrain, land, height):
        grid = chart.transform
        xmax, nmin = grid*(land.shape[1], land.shape[0])
        photo = scene_rgb(terrain, read(terrain/'coast.vscene.json'),
                          (grid.c, -grid.f, xmax, -nmin), grid.a, require_coverage=False)
        rgb = np.asarray(photo, dtype=np.float32)/255.
        red, green, blue = np.moveaxis(rgb, -1, 0)
        chromatic = (green > red*1.025) & (green > blue*1.06) & (green-.5*(red+blue) > .017)
        vegetation = gaussian_filter(chromatic.astype(np.float32), max(.7, 1.4/grid.a))
        slope = np.hypot(*np.gradient(chart.ground, grid.a))
        return cls(rgb, vegetation, slope, land, height)


def feature_id(kind, geometry, key=None):
    # Centimetre rounding makes projected inputs insensitive to binary GeoJSON
    # formatting and vertex order. Provider IDs override geometry for mapped features.
    from shapely import set_precision
    value = str(key).encode() if key is not None else set_precision(geometry, .01).normalize().wkb
    return f'{kind}-{sha256(value).hexdigest()[:14]}'


class Inventory:
    def __init__(self, chart):
        self.crs = chart.outline_coordinates.target_crs
        self.to_geographic = Transformer.from_crs(self.crs, 4326, always_xy=True).transform
        self.features = {}

    def add(self, kind, geometry, status, basis, *, key=None, **fields):
        identifier = feature_id(kind, geometry, key)
        self.features[identifier] = {'type': 'Feature', 'id': identifier,
            'geometry': mapping(transform(self.to_geographic, geometry)),
            'properties': {'class': kind, 'status': status, 'evidence': basis, **fields}}
        return identifier

    def write(self, path):
        dump(path, {'type': 'FeatureCollection', 'features': [self.features[x] for x in sorted(self.features)]})

    def counts(self):
        counts = {}
        for entry in self.features.values():
            kind, stage = (entry['properties'][field] for field in ('class', 'status'))
            counts.setdefault(kind, {})[stage] = counts.setdefault(kind, {}).get(stage, 0)+1
        return counts


def pixel_polygons(mask, chart, min_area):
    for geom, value in shapes(mask.astype('uint8'), mask=mask, transform=chart.transform, connectivity=4):
        polygon = shape(geom)
        if value and polygon.is_valid and polygon.area >= min_area:
            yield polygon


def infer_roofs(chart, evidence, plot, mapped, road_lines, water, inventory, *, publish):
    """Accept only coherent, low-vegetation raised surfaces with roof-like geometry."""
    height = evidence.height
    step = chart.transform.a
    if height is None or step > 1.5:
        return []
    excluded = [geometry.buffer(2.) for geometry in mapped]
    excluded += [line.buffer(3.) for line in road_lines]
    excluded += water
    clean = evidence.land & ~mask_geometries(excluded, chart) & (evidence.green < .31)
    clean &= mask_geometries([plot.buffer(-step)], chart) & (evidence.slope < .48)
    raised = clean & (height >= 2.2) & (height <= 70.)
    raised = binary_closing(binary_opening(raised), iterations=max(1, round(.75/step))) & clean
    roofs = []
    for polygon in pixel_polygons(raised, chart, 18.):
        rectangle = polygon.minimum_rotated_rectangle
        dimensions = np.linalg.norm(np.diff(np.asarray(rectangle.exterior.coords), axis=0), axis=1)
        if min(dimensions) < 3. or max(dimensions) > 85.:
            continue
        coverage = polygon.area/rectangle.area
        if coverage < .68:
            continue
        footprint = polygon.simplify(.65*step, preserve_topology=True)
        west, south, east, north = footprint.bounds
        c0, r0 = (~chart.transform)*(west, north)
        c1, r1 = (~chart.transform)*(east, south)
        rows, cols = np.mgrid[int(r0):math.ceil(r1), int(c0):math.ceil(c1)]
        x, y = chart.transform*(cols+.5, rows+.5)
        inside = contains_xy(footprint, x, y) & raised[rows, cols]
        xyz = np.column_stack((x[inside], y[inside], (chart.ground[rows, cols]+height[rows, cols])[inside]))
        if len(xyz) < 10:
            continue
        horizontal = xyz[:, :2]-xyz[:, :2].mean(axis=0)
        design = np.column_stack((np.ones(len(xyz)), horizontal))
        plane = np.linalg.lstsq(design, xyz[:, 2], rcond=None)[0]
        residual = float(np.quantile(np.abs(design@plane-xyz[:, 2]), .80))
        # A gable or ambiguous raised surface remains reviewable. Yielding an
        # object requires both surveyed height support and a coherent planform.
        strong = coverage >= .80 and residual <= .45 and np.linalg.norm(plane[1:]) <= .46
        status = 'reconstructed' if strong and publish else 'review'
        identifier = inventory.add('building', footprint, status, 'orthophoto, DSM minus DTM and roof shape',
                                   outline='inferred', rectangularity=round(coverage, 3),
                                   plane_residual_m=round(residual, 2))
        if status == 'reconstructed':
            roofs.append((footprint, {'terrain_id': identifier, 'terrain_basis': 'inferred'}))
    return roofs


def vegetation_zones(chart, evidence, plot, features, inventory, output, *, include_tree_cover=False):
    clear = ~mask_geometries([item.buffer(1.5) for item in features], chart)
    cover = evidence.land & clear & mask_geometries([plot], chart)
    green = cover & (evidence.green > .60) & (evidence.slope < .64)
    height = evidence.height
    if height is None:
        # Image-only areas are usable for grass preview, with lower certainty
        # and no tree height. A high-slope or dark forest patch stays untouched.
        intensity = evidence.rgb.mean(axis=-1)
        grass = green & (intensity > .25)
        tree = np.zeros_like(grass)
        basis = 'open low-slope green image areas; cover height unverified'
    else:
        grass = green & np.isfinite(height) & (height < .65)
        tree = (cover & (evidence.green > .52) & np.isfinite(height) & (height > 2.8) & (height < 35.)
                if include_tree_cover else np.zeros_like(grass))
        basis = 'orthophoto green cover supported by DSM minus DTM'
    grass &= binary_opening(grass)
    grassy = list(pixel_polygons(grass, chart, 8.))
    grass = mask_geometries(grassy, chart)
    for polygon in grassy:
        inventory.add('grass', polygon.simplify(.65*chart.transform.a), 'display', basis)
    for polygon in pixel_polygons(tree, chart, 14.):
        inventory.add('tree-cover', polygon.simplify(.65*chart.transform.a), 'detected',
                      'orthophoto and surveyed above-ground return')
    labels = np.zeros(cover.shape, dtype=np.uint8)
    labels[grass], labels[tree] = 1, 2
    write_tiff(output, labels[None], chart.outline_coordinates.target_crs, chart.transform)
    return grass


def review_unmapped_water(chart, evidence, plot, mapped, roads, buildings, inventory):
    red,green,blue=np.moveaxis(evidence.rgb,-1,0)
    retention=(green>.095) & (green>=red*1.10) & (blue>=red*.84) & (evidence.green<.22)
    allowed=evidence.land & (evidence.slope<.12) & mask_geometries([plot],chart)
    obstructions=[geom.buffer(2.) for geom in mapped+buildings]+[line.buffer(3.) for line in roads]
    spread=max(3,round(9./chart.transform.a))
    lower_neighborhood=(maximum_filter(chart.ground,spread)-chart.ground)>.38
    calm=(chart.ground-minimum_filter(chart.ground,3))<.16
    suspect=binary_opening(retention & allowed & lower_neighborhood & calm & ~mask_geometries(obstructions,chart))
    for polygon in pixel_polygons(suspect,chart,14.):
        inventory.add('water',polygon.simplify(.6*chart.transform.a),'review',
                      'water-like colour in a low area; shoreline and level need corroboration')


def unmapped_crossings(roads, water, bridges, inventory):
    if not water:
        return
    wet = union_all(water)
    known = union_all([line.buffer(6.) for line in bridges])
    for line, attrs in roads:
        for crossing in parts(line.intersection(wet).difference(known), {'LineString'}):
            if crossing.length >= 5.:
                inventory.add('bridge', crossing, 'review', 'road crosses mapped water; bridge and culvert need distinction',
                              name=attrs.get('full_road_name', attrs.get('name')))
