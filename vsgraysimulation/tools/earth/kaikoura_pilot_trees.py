#!/usr/bin/env python3
"""Reconstruct canopy envelopes from classified Kaikōura airborne LiDAR."""

import argparse
from collections import Counter
from dataclasses import dataclass
from hashlib import sha256
import json
import math
from pathlib import Path
import shutil

import laspy
import numpy as np
from PIL import Image
from pyproj import CRS, Transformer
import rasterio
from scipy.ndimage import gaussian_filter, map_coordinates, maximum_filter
from scipy.spatial import cKDTree


LIDAR_CATALOG = ('https://data.linz.govt.nz/layer/d3W4LqJLJVgvSPg/'
                 'canterbury-kaikoura-and-waimakariri-lidar-point-cloud-2022/')
LIDAR_DOI = 'https://doi.org/10.5069/G9Z60M78'


def digest(path):
    with path.open('rb') as stream:
        checksum = sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            checksum.update(block)
    return checksum.hexdigest()


def sample_raster(raster, pixels, x, y):
    column, row = (~raster.transform) * (x, y)
    return map_coordinates(pixels, [row - .5, column - .5], order=1,
                           mode='constant', cval=np.nan)


def read_surface(raster):
    return raster.read(1, masked=True).astype(np.float32).filled(np.nan)


def intersects_bounds(points, bounds, padding=0.):
    west, north, east, south = bounds
    return ((points[:, 0] >= west - padding) & (points[:, 0] < east + padding) &
            (points[:, 1] >= north - padding) & (points[:, 1] < south + padding))


def observed_vegetation(files, ground, local_crs, bounds):
    to_local = Transformer.from_crs(2193, local_crs, always_xy=True)
    to_nztm = Transformer.from_crs(local_crs, 2193, always_xy=True)
    west, north, east, south = bounds
    padding = 12.
    easting, northing = to_nztm.transform([west - padding, east + padding] * 2,
                                           [-south - padding] * 2 + [-north + padding] * 2)
    ground_grid = read_surface(ground)
    classes = Counter()
    positions = []
    heights = []
    return_classes = []
    records = []
    for path in files:
        with laspy.open(path) as reader:
            file_crs = reader.header.parse_crs()
            if file_crs is None or [c.to_epsg() for c in file_crs.sub_crs_list] != [2193, 7839]:
                raise ValueError(f'Expected NZTM2000 and NZVD2016 point coordinates in {path}')
            records.append({'file': path.name, 'sha256': digest(path), 'points': reader.header.point_count})
            for points in reader.chunk_iterator(300_000):
                x, y = np.asarray(points.x), np.asarray(points.y)
                candidates = ((x >= min(easting)) & (x <= max(easting)) &
                              (y >= min(northing)) & (y <= max(northing)) &
                              (np.asarray(points.withheld) == 0) & (np.asarray(points.overlap) == 0))
                x, y = x[candidates], y[candidates]
                eastings, northings = to_local.transform(x, y)
                local = np.column_stack((eastings, -northings))
                extent = intersects_bounds(local, bounds, padding)
                code = np.asarray(points.classification[candidates])
                values, counts = np.unique(code[extent & intersects_bounds(local, bounds)], return_counts=True)
                classes.update({int(value): int(count) for value, count in zip(values, counts)})
                vegetation = extent & np.isin(code, (3, 4, 5))
                above = np.asarray(points.z)[candidates][vegetation] - sample_raster(
                    ground, ground_grid, x[vegetation], y[vegetation])
                # Keep measured low vegetation for the crown width, but suppress
                # grazing returns immediately beside ground or extreme outliers.
                usable = np.isfinite(above) & (above >= .5) & (above < 35.)
                positions.append(local[vegetation][usable])
                heights.append(above[usable])
                return_classes.append(code[vegetation][usable])
    return np.concatenate(positions), np.concatenate(heights), np.concatenate(return_classes), classes, records


@dataclass
class Crown:
    center: np.ndarray
    canopy_offset: np.ndarray
    axes: np.ndarray
    width: np.ndarray
    height: float
    lower_height: float
    measurements: dict
    samples: np.ndarray


def reconstruct_crowns(points, above, return_classes, bounds, limit, *, excluded=None, balance_step=None):
    if not len(points):
        return []
    grid_step = .5
    origin = np.array(bounds[:2]) - 12.
    size = np.ceil((np.array(bounds[2:]) - origin + 12.) / grid_step).astype(int)
    x, z = np.minimum(np.floor((points - origin) / grid_step).astype(int), size - 1).T
    field = np.zeros(tuple(size[::-1]), dtype=np.float32)
    np.maximum.at(field, (z, x), above)
    support = gaussian_filter((field > 0).astype(np.float32), 1.35)
    canopy = gaussian_filter(field, 1.35) / np.maximum(.18, support)
    maxima = (canopy == maximum_filter(canopy, size=7)) & (canopy >= 2.45) & (support > .28)
    row, col = np.nonzero(maxima)
    locations = origin + grid_step * (np.column_stack((col, row)) + .5)
    ordered = np.argsort(-canopy[row, col], kind='stable')
    tree = cKDTree(points)
    seeds = []
    seed_heights = []
    for i in ordered:
        location = locations[i]
        h = float(canopy[row[i], col[i]])
        if seeds:
            separation = np.maximum(2.0, np.minimum(seed_heights, h) * .47)
            if np.any(np.linalg.norm(seeds - location, axis=1) < separation):
                continue
        nearby = tree.query_ball_point(location, np.clip(.43 * h + .9, 1.7, 5.2))
        if np.count_nonzero(above[nearby] >= max(1.55, .5 * h)) >= 14:
            seeds.append(location)
            seed_heights.append(h)
    if not seeds:
        return []
    distances, owners = cKDTree(seeds).query(points)
    owner_order = np.argsort(owners, kind='stable')
    offsets = np.r_[0, np.bincount(owners, minlength=len(seeds)).cumsum()]
    crowns = []
    for i, (seed, peak) in enumerate(zip(seeds, seed_heights)):
        if not intersects_bounds(seed[None, :], bounds)[0]:
            continue
        radius = np.clip(.62 * peak + .8, 2.1, 6.0)
        group = owner_order[offsets[i]:offsets[i+1]]
        indices = group[(distances[group] < radius) & (above[group] >= max(.85, .32 * peak))]
        if len(indices) < 20:
            continue
        xy, h = points[indices], above[indices]
        lower, top = np.quantile(h, [.10, .985])
        if top < 2.55:
            continue
        center = np.median(xy[(h >= .60 * top) & (h <= top)], axis=0)
        if not intersects_bounds(center[None, :], bounds)[0]:
            continue
        if excluded is not None and intersects_bounds(center[None, :], excluded)[0]:
            continue
        _, axes = np.linalg.eigh(np.cov(xy.T))
        axes = axes[:, ::-1]
        if np.linalg.det(axes) < 0:
            axes[:, 1] *= -1.
        horizontal = (xy - center) @ axes
        minimum, maximum = np.quantile(horizontal, [.055, .945], axis=0)
        width = maximum - minimum
        if min(width) < .75:
            continue
        below = min(lower, .72 * top)
        class_counts = Counter(int(code) for code in return_classes[indices])
        measurements = {'top_agl_m': round(float(top), 3), 'crown_width_m': width.round(3).tolist(),
                        'crown_base_agl_m': round(float(lower), 3),
                        'assigned_returns': int(h.size), 'classes': dict(sorted(class_counts.items()))}
        local_samples = np.column_stack((xy[:, 0] - center[0], h, xy[:, 1] - center[1]))
        crowns.append(Crown(center, axes @ ((minimum + maximum) * .5), axes, width, float(top),
                            float(below), measurements, local_samples))
        if balance_step is None and len(crowns) == limit:
            break
    if balance_step:
        # Allocate crowns across the whole survey before adding more to the
        # tallest stands. Keep the strongest measured candidate in each cell.
        cells = {}
        for crown in crowns:
            cell = tuple(np.floor((crown.center-np.asarray(bounds[:2]))/balance_step).astype(int))
            cells.setdefault(cell, []).append(crown)
        ranked = [(rank, -crown.height, crown) for cell in cells.values()
                  for rank,crown in enumerate(cell)]
        ranked.sort(key=lambda entry: entry[:2])
        crowns = [entry[2] for entry in ranked[:limit]]
    return sorted(crowns, key=lambda c: (float(c.center[0]), float(c.center[1])))


class Mesh:
    def __init__(self):
        self.points = []
        self.faces = []

    def add(self, points, faces, material):
        start = len(self.points) + 1
        self.points.extend(points)
        self.faces.extend((material, tuple(start + i for i in face)) for face in faces)

    def tube(self, path, radii, material, sides=7):
        vertices = []
        indices = []
        angles = np.arange(sides) * math.tau / sides
        for i, (center, r) in enumerate(zip(path, radii)):
            tangent = path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)]
            tangent /= np.linalg.norm(tangent)
            side = np.cross(tangent, (0., 1., 0.))
            if np.linalg.norm(side) < .1:
                side = np.cross(tangent, (1., 0., 0.))
            side /= np.linalg.norm(side)
            second = np.cross(tangent, side)
            vertices.extend(center + r * (np.cos(angles[:, None]) * side + np.sin(angles[:, None]) * second))
        for ring in range(len(path) - 1):
            for i in range(sides):
                a = ring * sides + i
                b = ring * sides + (i + 1) % sides
                indices.extend([(a, b, a + sides), (b, b + sides, a + sides)])
        end = (len(path) - 1) * sides
        for i in range(1, sides - 1):
            indices.extend([(0, i + 1, i), (end, end + i, end + i + 1)])
        self.add(vertices, indices, material)

    def leaf(self, center, spread, angle, rake, material):
        # A curved five-sided leaf stays legible at the retained voxel size.
        # The middle rib separates its two reflecting orientations.
        tangent = np.array([math.cos(angle), rake, math.sin(angle)])
        tangent /= np.linalg.norm(tangent)
        side = np.array([-math.sin(angle), .19, math.cos(angle)])
        normal = np.cross(tangent, side)
        vein = center + .125 * spread * normal
        vertices = [center - .62 * spread * tangent,
                    center - .25 * spread * tangent + .37 * spread * side,
                    center + .30 * spread * tangent + .30 * spread * side,
                    center + .65 * spread * tangent,
                    center + .25 * spread * tangent - .33 * spread * side,
                    center - .25 * spread * tangent - .36 * spread * side, vein]
        triangles = [(6, i, (i+1) % 6) for i in range(6)]
        self.add(vertices, [*triangles, *(face[::-1] for face in triangles)], material)

    def foliage_spray(self, center, radii, axes, angle, rng, material):
        # Tapered foliage masses represent bunches of leaves below screen and
        # voxel resolution. Small individual leaves break up their outlines.
        sides = 7
        vertices = [center - [0., radii[1], 0.]]
        for ring, (height, scale) in enumerate(((-.44, .71), (.32, .93))):
            for i in range(sides):
                phi = angle + (i + .28 * ring) * math.tau / sides + rng.uniform(-.13, .13)
                silhouette = scale * rng.uniform(.76, 1.16)
                spread = axes @ (radii[[0, 2]] * silhouette * np.array([math.cos(phi), math.sin(phi)]))
                vertices.append(center + [spread[0], radii[1] * (height + rng.uniform(-.15, .15)), spread[1]])
        cap = len(vertices)
        tilt = axes @ (radii[[0, 2]] * .21 * np.array([math.cos(angle), math.sin(angle)]))
        vertices.append(center + [tilt[0], radii[1], tilt[1]])
        faces = []
        for i in range(sides):
            a, b = 1 + i, 1 + (i + 1) % sides
            faces.extend([(0, a, b), (a, a + sides, b), (b, a + sides, b + sides),
                          (a + sides, cap, b + sides)])
        self.add(vertices, faces, material)

    def save(self, path):
        lines = ['# Procedural tree envelope derived from airborne LiDAR', 'mtllib vegetation.mtl']
        lines.extend(f'v {x:.5f} {y:.5f} {z:.5f}' for x, y, z in self.points)
        prior = None
        for material, indices in self.faces:
            if material != prior:
                lines.append(f'usemtl {material}')
                prior = material
            lines.append('f ' + ' '.join(map(str, indices)))
        path.write_text('\n'.join(lines) + '\n', encoding='utf-8')


def roadside_spray(mesh, center, radii, axes, angle, rng, material):
    # Split branch-scale masses where the driver can resolve them. The lobes
    # remain a cohesive part of the crown instead of separate large leaf cards.
    largest = max(radii)
    if largest <= .35:
        mesh.foliage_spray(center, radii, axes, angle, rng, material)
        return
    count = int(np.clip(np.ceil(largest * 6.), 3, 8))
    for cluster in range(count):
        phi = angle + cluster * 2.39996323 + rng.uniform(-.32, .32)
        height = 2. * ((cluster + .5) / count) - 1.
        reach = rng.uniform(.53, .80) * math.sqrt(1. - height * height)
        shift = axes @ (radii[[0, 2]] * reach * np.array([math.cos(phi), math.sin(phi)]))
        point = center + [shift[0], radii[1] * height * .65, shift[1]]
        sizes = np.minimum(radii * rng.uniform(.43, .64, size=3), [.39, .31, .39])
        mesh.foliage_spray(point, sizes, axes, phi, rng, material if cluster == 0 else f'leaf_{rng.integers(0, 5)}')
        for leaf in range(3):
            yaw = phi + leaf * 1.9 + rng.uniform(-.33, .33)
            twig = axes @ (sizes[[0, 2]] * .95 * np.array([math.cos(yaw), math.sin(yaw)]))
            mesh.leaf(point + [twig[0], sizes[1] * rng.uniform(-.48, .63), twig[1]],
                      rng.uniform(.095, .155), yaw, rng.uniform(-.65, .75), f'leaf_{rng.integers(0, 5)}')


def make_tree(crown, seed, roadside=False, *, compact=False):
    rng = np.random.default_rng(seed)
    trunk = Mesh()
    foliage = [Mesh(), Mesh()]
    emit = roadside_spray if roadside else Mesh.foliage_spray
    span = crown.height - crown.lower_height
    half_width = crown.width * .5
    middle = crown.lower_height + span * .5
    center = np.array([crown.canopy_offset[0], middle, crown.canopy_offset[1]])
    diameter = float(np.clip(crown.height * .046, .11, .42))
    tip = np.array([center[0] * .48, crown.height - span * .30, center[2] * .48])
    trunk.tube(np.array([[0., -.17, 0.], [.045, middle * .51, -.031], tip]),
               np.array([.55, .44, .09]) * diameter, 'bark')
    twist = rng.uniform(0., math.tau)
    clusters = 9 if compact else 13
    for cluster in range(clusters):
        tier = int(cluster >= (clusters+1)//2)
        angle = cluster * 2.39996323 + twist
        reach = rng.uniform(.28, .56) * (1. - tier * .19)
        offset = crown.axes @ (half_width * reach * np.array([math.cos(angle), math.sin(angle)]))
        height = crown.lower_height + span * rng.uniform(*((.17, .47) if tier == 0 else (.52, .77)))
        crown_point = np.array([center[0] + offset[0], height, center[2] + offset[1]])
        attached = np.array([tip[0] * .45, height * rng.uniform(.59, .75), tip[2] * .45])
        elbow = .60 * attached + .40 * crown_point
        elbow[1] += .16 * span
        trunk.tube(np.array([attached, elbow, crown_point]),
                   diameter * np.array([.25, .14, .04]), 'branch', 6)
        spread = half_width * rng.uniform(.29, .44) * (1. - tier * .14)
        radii = np.array([spread[0], span * rng.uniform(.105, .145), spread[1]])
        emit(foliage[tier], crown_point, radii, crown.axes, angle, rng, 'leaf_3')
        sprays = 3 if compact else 4
        for spray in range(sprays):
            phi = angle + spray * math.tau / sprays + rng.uniform(-.34, .34)
            xy = crown.axes @ (spread * rng.uniform(.38, .70) * np.array([math.cos(phi), math.sin(phi)]))
            tip_point = crown_point + [xy[0], radii[1] * rng.uniform(-.44, .61), xy[1]]
            twig_start = .65 * crown_point + .35 * elbow
            foliage[tier].tube(np.array([twig_start, tip_point]), diameter * np.array([.105, .021]), 'branch', 5)
            spray_size = radii * rng.uniform(.43, .66)
            emit(foliage[tier], tip_point, spray_size, crown.axes, phi, rng, f'leaf_{spray}')
        for leaf_index in range(8 if compact else 13):
            radius = rng.uniform(.59, 1.04)
            phi = leaf_index * 2.39996323 + angle
            vertical = rng.uniform(-1., 1.)
            lateral = radius * math.sqrt(1. - vertical * vertical)
            xy = crown.axes @ (spread * lateral * np.array([math.cos(phi), math.sin(phi)]))
            at = crown_point + np.array([xy[0], radius * vertical * radii[1], xy[1]])
            at[1] = np.clip(at[1], crown.lower_height, crown.height - .12)
            leaf_size = float(np.clip(min(half_width) * rng.uniform(.063, .17), .10, .23))
            foliage[tier].leaf(at, leaf_size, phi, rng.uniform(-.65, .78), f'leaf_{rng.integers(0, 5)}')
    # Fill out the upper shoots immediately below the observed top height.
    peak = np.array([center[0], crown.height - .090 * span, center[2]])
    outer = np.array([half_width[0] * .27, .090 * span, half_width[1] * .27])
    if roadside:
        # The smaller clusters should still reach the measured top.
        outer[1] = min(outer[1], .30)
        peak[1] = crown.height - outer[1]
    emit(foliage[1], peak, outer, crown.axes, twist, rng, 'leaf_2')
    for i in range(14):
        angle = i * 2.39996323 + twist
        at = peak.copy()
        at[[0, 2]] += rng.uniform(.4, 1.) * outer[[0, 2]] * np.array([math.cos(angle), math.sin(angle)])
        at[1] += rng.uniform(-.8, .55) * outer[1]
        foliage[1].leaf(at, .17, angle, rng.uniform(-.5, .5), f'leaf_{i % 5}')
    return trunk, foliage


def palette(path):
    colors = {'bark': (.27, .21, .155), 'branch': (.33, .26, .185),
              'leaf_0': (.235, .355, .128), 'leaf_1': (.285, .401, .155),
              'leaf_2': (.322, .433, .175), 'leaf_3': (.184, .305, .105),
              'leaf_4': (.251, .371, .153)}
    lines = [f'newmtl {name}\nKd {r:g} {g:g} {b:g}\nKs 0.03 0.03 0.03\nNs 18\nillum 2'
             for name, (r, g, b) in colors.items()]
    path.write_text('\n\n'.join(lines) + '\n', encoding='utf-8')


LEAF_COLORS = {'branch': (97, 79, 56), 'spray_shadow': (59, 91, 39),
               'spray_base': (74, 112, 49), 'spray_sun': (93, 132, 62),
               'spray_tip': (112, 147, 71)}
LEAF_BANDS = {name: index for index, name in enumerate(LEAF_COLORS)}


def palette_uv(material, u, v):
    return (LEAF_BANDS[material] + .096 + .808 * u) / len(LEAF_BANDS), .05 + .9 * v


class LeafMesh(Mesh):
    def __init__(self):
        super().__init__()
        self.vertex_attributes = []

    def tube(self, path, radii, material, sides=7):
        super().tube(path, radii, material, sides)
        for ring, center in enumerate(path):
            start = len(self.points) - sides * (len(path) - ring)
            for i, vertex in enumerate(self.points[start:start + sides]):
                n = vertex - center
                self.vertex_attributes.append((*palette_uv(material, i / sides, ring / (len(path) - 1)),
                                               n / np.linalg.norm(n)))

    def blade(self, base, direction, bank, size, width, material):
        forward = direction / np.linalg.norm(direction)
        side = np.cross(forward, np.array([0., 1., 0.]))
        side /= max(np.linalg.norm(side), 1.e-8)
        normal = np.cross(side, forward)
        side = side * math.cos(bank) + normal * math.sin(bank)
        normal = np.cross(side, forward)
        # Each blade connects to a petiole. A central vein avoids flat cards.
        profile = ((0., 0., 0.), (-.50, .34, -.023), (-.37, .73, -.045),
                   (0., 1., -.13), (.40, .70, -.046), (.50, .30, -.021), (0., .46, .055))
        points = [base + size * (forward * y + width * side * x + normal * z) for x, y, z in profile]
        faces = [(6, i, (i + 1) % 6) for i in range(6)]
        normals = [normal - side * x * .45 + forward * ((y - .36) * .36) for x, y, _ in profile]
        # A leaf's thin profile should remain visible from either direction.
        for i in (1, -1):
            self.add(points, faces if i == 1 else [face[::-1] for face in faces], material)
            for point, n in zip(profile, normals):
                x, y, _ = point
                self.vertex_attributes.append((*palette_uv(material, x + .5, y), i * n / np.linalg.norm(n)))

    def save(self, path):
        lines = ['# Kaikōura tree crown display', 'mtllib leaves.mtl', 's off']
        lines.extend(f'v {x:.5f} {y:.5f} {z:.5f}' for x, y, z in self.points)
        for uv_x, uv_y, normal in self.vertex_attributes:
            lines.append(f'vt {uv_x:.4f} {uv_y:.4f}')
            lines.append(f'vn {normal[0]:.5f} {normal[1]:.5f} {normal[2]:.5f}')
        lines.append('usemtl tree_surface')
        lines.extend('f ' + ' '.join(f'{i}/{i}/{i}' for i in indices) for _, indices in self.faces)
        path.write_text('\n'.join(lines) + '\n', encoding='utf-8')


def leaf_materials(directory):
    (directory / 'leaves.mtl').write_text('newmtl tree_surface\nKd 1 1 1\nKs 0.035 0.035 0.035\n'
                                         'Pr 0.75\nillum 2\nmap_Kd leaf-surface.png\n', encoding='utf-8')
    # All geometry shares one sRGB texture. UV gutters retain the shade
    # swatches when sampling the atlas from a coarser mip.
    y, x = np.mgrid[0:1:96j, -.5:.5:96j]
    y = 1. - y
    veins = np.exp(-np.square((np.mod(y - np.abs(x) * .86 + .052, .12) - .06) / .010))
    center = np.exp(-np.square(x / (.02 - y * .01)))
    tone = .95 + .065 * y - .085 * np.abs(x) + .095 * center + .045 * veins
    grain = np.random.default_rng(482).normal(0., .013, size=tone.shape)
    bark = .91 + .105 * np.sin(x * 91. + .6 * np.sin(y * 5.)) + .042 * np.sin(x * 138.)
    bands = [((bark if name == 'branch' else tone) + grain)[..., None] * np.asarray(color)
             for name, color in LEAF_COLORS.items()]
    pixels = np.clip(np.rint(np.concatenate(bands, axis=1)), 0, 255).astype(np.uint8)
    Image.fromarray(pixels).save(directory / 'leaf-surface.png')


def crown_guides(crown, tier):
    # Separate measured returns by height and azimuth, keeping the asymmetry
    # of the observed crown instead of distributing identical spheres.
    cloud = crown.samples
    horizontal = (cloud[:, [0, 2]] - crown.canopy_offset) @ crown.axes
    radii = np.maximum(.55, crown.width * .5)
    radius = np.linalg.norm(horizontal / radii, axis=1)
    phi = np.arctan2(horizontal[:, 1] / radii[1], horizontal[:, 0] / radii[0])
    span = crown.height - crown.lower_height
    split = crown.lower_height + .50 * span
    vertical = ((cloud[:, 1] >= crown.lower_height) & (cloud[:, 1] <= crown.height) &
                ((cloud[:, 1] >= split) == bool(tier)))
    guides = []
    for start in np.linspace(-math.pi, math.pi, 8, endpoint=False):
        sector = (np.mod(phi - start, math.tau) < math.tau / 8.) & vertical & (radius <= 1.15)
        if np.count_nonzero(sector) < 5:
            continue
        distal = sector & (radius >= np.quantile(radius[sector], .45))
        local = cloud[distal]
        target = np.median(local, axis=0)
        guides.append(target)
    if len(guides) < 3:
        # A small crown or an occluded side can lack enough distinct sectors.
        # Fill sparse coverage only between its observed centre and real hits.
        support = cloud[vertical & (radius <= 1.15)]
        if not len(support):
            support = cloud[np.argsort(abs(cloud[:, 1] - split))[:24]]
        for offset in range(4):
            guides.append(np.median(support[offset::4], axis=0) if len(support) > offset else np.median(support, axis=0))
    if tier:
        near_tip = cloud[(cloud[:, 1] >= crown.height - .11 * span) & (radius <= 1.15)]
        if len(near_tip):
            point = np.median(near_tip, axis=0)
            point[1] = crown.height - .18
            guides.append(point)
    return guides


def make_leaf_tier(crown, tier, pivot, seed, close):
    mesh = LeafMesh()
    rng = np.random.default_rng(seed)
    span = crown.height - crown.lower_height
    width = float(min(crown.width))
    shoots = np.linspace(.24, .97, 7 if close else 5)
    nodes = 7 if close else 5
    guides = crown_guides(crown, tier)
    neck = max(.22, min(1.35, .19 * span))
    leader = pivot + np.array([0., neck, 0.])
    mesh.tube(np.array([pivot - [0., .16, 0.], leader]), np.array([.07, .037]), 'branch', 7)
    for branch, guide in enumerate(guides):
        # Branch collars embed into the trunk close to the same point used
        # by the runtime wind pivot. Even the apex has a connected leader.
        rise = min(neck, max(0., .28 * (guide[1] - pivot[1]))) * rng.uniform(.51, 1.)
        origin = pivot + np.array([0., rise, 0.])
        tip = guide.copy()
        tip[1] = max(origin[1] + .22, tip[1])
        arm = tip - origin
        if np.linalg.norm(arm[[0,2]]) < .14:
            phi = branch * 2.39996323
            arm[[0,2]] += .21 * np.array([math.cos(phi), math.sin(phi)])
        mid = origin + arm * .51
        mid[1] += min(.33, .10 * abs(arm[1]))
        tip = origin + arm
        root_radius = np.clip(np.linalg.norm(arm) * .0095, .015, .069)
        pivots = (1. - shoots[:, None])**2 * origin + 2. * (1. - shoots[:, None]) * shoots[:, None] * mid + shoots[:, None]**2 * tip
        controls = np.vstack((origin, (origin + mid) * .5, pivots, tip))
        radii = root_radius * np.interp(np.r_[0., .25, shoots, 1.], [0., .5, 1.], [1., .69, .18])
        mesh.tube(controls, radii, 'branch', 6)
        branch_heading = math.atan2(arm[2], arm[0])
        for shoot, (t, mount) in enumerate(zip(shoots, pivots)):
            yaw = branch_heading + (1. if shoot % 2 else -1.) * rng.uniform(.47, 1.31)
            reach = min(1.07, max(.25, width * rng.uniform(.105, .23) * (1.08 - .34 * t)))
            extension = reach * np.array([math.cos(yaw), rng.uniform(-.55, .63), math.sin(yaw)])
            twig_mid = mount + extension * .56 + [0., reach * .13, 0.]
            twig_tip = mount + extension
            along = np.linspace(0., 1., nodes + 2)
            q = along[:, None]
            stem = (1. - q)**2 * mount + 2. * (1. - q) * q * twig_mid + q**2 * twig_tip
            radius = reach * np.interp(along, [0., .5, 1.], [.024, .017, .0035])
            mesh.tube(stem, radius, 'branch', 5)
            for at, bud in zip(along[1:-1], stem[1:-1]):
                # Overlap staggered glossy leaflets around the twig, filling
                # the silhouette without a convex crown surface.
                for side in (-1., .18, 1.):
                    spread = yaw + side * rng.uniform(.62, 1.21)
                    tangent = np.array([math.cos(spread), rng.uniform(-.65, .66), math.sin(spread)])
                    size = rng.uniform(.205, .365) if close else rng.uniform(.315, .485)
                    size *= 1.13 - .28 * at
                    if bud[1] > crown.height - size:
                        tangent[1] = min(0., tangent[1])
                    selection = ('spray_shadow','spray_base','spray_sun','spray_tip')
                    grade = min(3, int((t * .72 + at * .55 + rng.uniform(-.18, .22)) * 3.))
                    mesh.blade(bud, tangent, rng.uniform(-.92,.89), size, rng.uniform(.65, .87), selection[max(0, grade)])
    return mesh


def tree_key(center):
    x, z = center
    marker = f'{round(x * 10):+05d}_{round(z * 10):+05d}'.replace('+', 'p').replace('-', 'm')
    return f'kaikoura-tree-{marker}'


def write_display_foliage(output, crowns, reference, anchor):
    document = json.loads(reference.read_text())
    if output.resolve() == reference.resolve().parent:
        raise ValueError('Choose an independent destination for visible foliage.')
    if document['anchor'] != anchor:
        raise ValueError('The display and authoritative tree anchors differ.')
    observations = {row['id']: row for row in document['observations']}
    by_id = {tree_key(crown.center): crown for crown in crowns}
    if set(observations) != set(by_id):
        raise ValueError('Observed canopy identifiers differ from the authoritative manifest.')
    for identifier, observed in observations.items():
        crown = by_id[identifier]
        for field in ('top_agl_m', 'crown_width_m', 'crown_base_agl_m', 'assigned_returns'):
            if observed[field] != crown.measurements[field]:
                raise ValueError(f'Observed canopy support changed for {identifier}')
    shutil.copytree(reference.parent / 'vegetation', output / 'vegetation', dirs_exist_ok=True)
    detail = output / 'foliage-display'
    detail.mkdir(exist_ok=True)
    leaf_materials(detail)
    close_count = 0
    for part in document['objects']:
        identifier = part['id']
        if 'foliage_wind' not in part:
            continue
        name, tier_name = identifier.split('-foliage-')
        crown = by_id[name]
        tier = int(tier_name == 'upper')
        if tier_name not in ('lower', 'upper'):
            raise ValueError(f'Unknown foliage height tier in {identifier}')
        seed = int.from_bytes(sha256(identifier.encode()).digest()[:4], 'little')
        pivot = np.asarray(part['foliage_wind']['pivot_m'])
        medium_name = identifier + '-medium.obj'
        make_leaf_tier(crown, tier, pivot, seed, False).save(detail / medium_name)
        part['display_obj'] = f'{detail.name}/{medium_name}'
        if observations[name].get('roadside_crown_subclusters'):
            close_count += 1
            fine_name = identifier + '-near.obj'
            make_leaf_tier(crown, tier, pivot, seed, True).save(detail / fine_name)
            part['display_lod_obj'] = part['display_obj']
            part['display_obj'] = f'{detail.name}/{fine_name}'
    document['measurement']['foliage_display'] = (
        'Display geometry uses twigs anchored at the existing wind pivots. Crown guides use classified LiDAR returns. '
        'Preceding geometry and voxel pitch are preserved in obj. Fine blades and the medium silhouette are procedural.')
    document['foliage_display'] = {'version': 1, 'near_parts': close_count,
        'authority': 'obj', 'primary_display': 'display_obj', 'alternate_display': 'display_lod_obj'}
    return document


def write_trees(output, crowns, terrain, anchor_altitude, road_route, *, compact=False):
    asset_directory = output / 'vegetation'
    asset_directory.mkdir(parents=True, exist_ok=True)
    palette(asset_directory / 'vegetation.mtl')
    x, z = np.array([crown.center for crown in crowns]).T
    heights = sample_raster(terrain, read_surface(terrain), x, -z) - anchor_altitude
    detailed = set()
    if road_route is not None:
        camera = np.loadtxt(road_route, usecols=(1, 3), ndmin=2)
        if not len(camera) or not np.isfinite(camera).all():
            raise ValueError('The roadside camera route must provide valid local coordinates.')
        distance, _ = cKDTree(camera).query(np.column_stack((x, z)))
        detailed = set(np.argsort(distance, kind='stable')[:5])
    objects = []
    observations = []
    for index, (crown, support) in enumerate(zip(crowns, heights)):
        if not math.isfinite(support):
            raise ValueError(f'Missing ellipsoidal terrain beneath measured crown {crown.center.tolist()}')
        x, z = crown.center
        key = tree_key(crown.center)
        seed = int.from_bytes(sha256(key.encode()).digest()[:4], 'little')
        trunk, crowns_mesh = make_tree(crown, seed, index in detailed, compact=compact and index not in detailed)
        position = [round(float(x), 4), round(float(support), 4), round(float(z), 4)]
        observation = {'id': key, 'position_m': position, **crown.measurements}
        if index in detailed:
            observation['roadside_crown_subclusters'] = True
        observations.append(observation)
        for name, mesh in zip(('trunk', 'foliage-lower', 'foliage-upper'), (trunk, *crowns_mesh)):
            filename = f'{key}-{name}.obj'
            mesh.save(asset_directory / filename)
            voxels = float(np.clip(crown.height * .028, .10, .22))
            part = {'id': f'{key}-{name}', 'position_m': position, 'obj': f'vegetation/{filename}',
                    'voxel_size_m': round(voxels, 3), 'fill_interior': False}
            if name != 'trunk':
                top = name == 'foliage-upper'
                at = [.0, crown.lower_height + (.34 if top else .09) *
                      (crown.height - crown.lower_height), .0]
                part['foliage_wind'] = {'pivot_m': [round(v, 3) for v in at],
                                        'sway_deg': 4.25 if top else 2.85,
                                        'flutter_hz': 1.36 if top else .88}
            objects.append(part)
    return objects, observations


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--las', type=Path, nargs='+', required=True)
    parser.add_argument('--dem', type=Path, required=True, help='Raw NZTM2000/NZVD2016 bare-earth DEM')
    parser.add_argument('--terrain', type=Path, required=True, help='Prepared ground in local AEQD/ellipsoid coordinates')
    parser.add_argument('--scene-provenance', type=Path, required=True, help='Published coastal terrain provenance')
    parser.add_argument('--bounds', type=float, nargs=4, metavar=('WEST', 'NORTH', 'EAST', 'SOUTH'),
                        default=(-420., 55., -220., 255.))
    parser.add_argument('--limit', type=int, default=32, help='Upper limit on the number of reconstructed trees')
    parser.add_argument('--balance-m', type=float, help='Spread the crown budget across survey cells of this size')
    parser.add_argument('--exclude', type=float, nargs=4, help='Retain previously built trees in these chart bounds')
    parser.add_argument('--compact', action='store_true', help='Use fewer leaf clusters beyond the detailed route')
    parser.add_argument('--road-view-route', type=Path, help='Use smaller foliage clusters in the five nearest trees')
    parser.add_argument('--display-reference', type=Path,
                        help='Preserve this authoritative tree manifest and generate independent twig and leaf display geometry')
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    west, north, east, south = args.bounds
    if not (west < east and north < south and 1 <= args.limit <= 512):
        parser.error('Bounds must be ordered and tree limit must be in [1, 512].')
    if args.balance_m is not None and args.balance_m <= 0.:
        parser.error('Crown distribution cell size must be positive.')
    scene = json.loads(args.scene_provenance.read_text())
    anchor = scene['anchor']
    if anchor[3] != 0.:
        parser.error('The pilot uses the coastal AEQD chart with zero heading.')
    local_crs = CRS.from_proj4(f'+proj=aeqd +lat_0={anchor[0]} +lon_0={anchor[1]} +datum=WGS84 +units=m')
    with rasterio.open(args.dem) as dem, rasterio.open(args.terrain) as terrain:
        if CRS.from_user_input(dem.crs).to_2d().to_epsg() != 2193 or not local_crs.equals(terrain.crs):
            parser.error('DEM or terrain projection does not match the coastal scene.')
        positions, heights, classes, counts, records = observed_vegetation(args.las, dem, local_crs, args.bounds)
        crowns = reconstruct_crowns(positions, heights, classes, args.bounds, args.limit,
                                    excluded=args.exclude, balance_step=args.balance_m)
        if not crowns:
            raise ValueError('No LiDAR canopy passed the pilot criteria.')
        args.out.mkdir(parents=True, exist_ok=True)
        if args.display_reference:
            manifest = write_display_foliage(args.out, crowns, args.display_reference, anchor)
            (args.out / 'trees.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2, allow_nan=False) + '\n',
                                               encoding='utf-8')
            print(f"{manifest['foliage_display']['near_parts']} fine foliage parts with authoritative source retained")
            return
        objects, observations = write_trees(args.out, crowns, terrain, anchor[2], args.road_view_route,
                                           compact=args.compact)
    manifest = {
        'version': 1,
        'anchor': anchor,
        'bounds_xz_m': args.bounds,
        'sources': {'catalog': LIDAR_CATALOG, 'doi': LIDAR_DOI, 'license': 'CC BY 4.0',
                    'attribution': 'Environment Canterbury Regional Council, Aerial Surveys, LINZ and OpenTopography',
                    'lidar': records, 'bare_earth_dem': {'file': args.dem.name, 'sha256': digest(args.dem)},
                    'classified_returns_in_bounds': dict(sorted(counts.items()))},
        'measurement': {'method': 'Classes 3–5 above NZVD2016 DEM, 0.5 m canopy-height model, local maxima and nearest peak assignment. Crown top uses the 98.5 percentile. Widths use the 5.5–94.5 percent range.',
                        'modelled': 'Crown instances fit these envelopes. Trunk location and diameter, species, forms of branches and leaflets, palette and wind coefficients are inferred.',
                        'foliage_mesh': 'Tapered leaf clusters on branching stalks with smaller individual leaves along their outlines.',
                        'coverage': 'The maximum number of generated crowns is bounded by the display budget.'},
        'observations': observations,
        'objects': objects,
    }
    if args.balance_m:
        manifest['measurement']['distribution_cell_m'] = args.balance_m
    if args.exclude:
        manifest['retained_prior_bounds_xz_m'] = args.exclude
    (args.out / 'trees.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2, allow_nan=False) + '\n',
                                       encoding='utf-8')
    print(f'{len(observations)} observed canopy envelopes, {len(objects)} display parts')


if __name__ == '__main__':
    main()
