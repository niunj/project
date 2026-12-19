#!/usr/bin/env python3
"""Prepare the AccuCities TQ3280 Level 3 OBJ as an Earth scene."""
import argparse
from array import array
from collections import defaultdict
import math
from pathlib import Path

import numpy as np
from rasterio.features import rasterize
from scipy.ndimage import distance_transform_edt

from build_taipei_urban import ROOT, WORLD, dump, local_frame, sample_raster, terrain_grid, write_raster


ANCHOR = (121.5116615517, 25.0402623692)
SOURCE_CENTRE = (501.6, 505.9)
GROUND_CLASSES = ("TERRAIN", "GREEN_SPACE", "MAN_MADE_SURFACE", "ROAD", "RAIL", "WATER")
GROUND_COLORS = ((156, 151, 142), (91, 111, 75), (143, 139, 133),
                 (97, 99, 100), (97, 90, 84), (75, 107, 118))
ASSET_ORIGIN = "https://accucities.com/product/tq3280-free-3d-london-samples/"
ASSET_LICENSE = "https://creativecommons.org/licenses/by-sa/4.0/"


def read_obj(path):
    vertices, normals = array("d"), array("f")
    groups = defaultdict(list)
    name, material = "", ""
    with path.open("rb") as stream:
        for line in stream:
            fields = line.split()
            if not fields:
                continue
            opcode = fields[0]
            if opcode == b"v":
                vertices.extend(map(float, fields[1:4]))
            elif opcode == b"vn":
                normals.extend(map(float, fields[1:4]))
            elif opcode == b"o":
                name = fields[1].decode()
            elif opcode == b"usemtl":
                material = fields[1].decode()
            elif opcode == b"f":
                corners = [token.split(b"/") for token in fields[1:]]
                vertex_ids = [int(corner[0]) - 1 for corner in corners]
                normal_ids = [int(corner[2]) - 1 if len(corner) > 2 and corner[2] else -1
                              for corner in corners]
                for i in range(1, len(corners) - 1):
                    groups[(name, material)].append([vertex_ids[j] for j in (0, i, i+1)] +
                                                    [normal_ids[j] for j in (0, i, i+1)])

    xyz = np.asarray(vertices).reshape(-1, 3) * .01  # Publisher OBJ is in centimetres.
    xyz[:, [0, 2]] -= SOURCE_CENTRE
    return (xyz, np.asarray(normals).reshape(-1, 3),
            {key: np.asarray(faces, dtype=np.int32) for key, faces in groups.items()})


def ground_from_mesh(vertices, groups, shape, grid, east, north):
    triangles, classes = [], []
    for layer, name in enumerate(GROUND_CLASSES):
        for (kind, _), faces in groups.items():
            if kind != name:
                continue
            points = vertices[faces[:, :3]]
            cross = np.cross(points[:, 1] - points[:, 0], points[:, 2] - points[:, 0])
            surface = (abs(cross[:, 1]) > 1e-6) & (points[:, :, 1].max(axis=1) > -4.90)
            triangles.append(points[surface])
            classes.extend([layer] * int(surface.sum()))
    if not triangles:
        raise ValueError("the OBJ has none of the expected TQ3280 ground layers")
    points = np.concatenate(triangles)
    polygons = []
    for i, cell in enumerate(points):
        ring = [(east + p[0], north - p[2]) for p in cell]
        polygons.append(({"type": "Polygon", "coordinates": [ring + ring[:1]]}, i+1))
    owner = rasterize(polygons, out_shape=shape, transform=grid, dtype="int32")
    del polygons
    valid = owner > 0
    row, col = np.nonzero(valid)
    a, b, c = points[owner[valid] - 1].transpose((1, 0, 2))
    x, y = grid * (col + .5, row + .5)
    rx, rz = x - east - a[:, 0], north - y - a[:, 2]
    ab, ac = b - a, c - a
    det = ab[:, 0]*ac[:, 2] - ab[:, 2]*ac[:, 0]
    u = (rx*ac[:, 2] - rz*ac[:, 0]) / det
    v = (ab[:, 0]*rz - ab[:, 2]*rx) / det
    elevations = np.zeros(shape, np.float32)
    elevations[valid] = a[:, 1] + u*ab[:, 1] + v*ac[:, 1]
    labels = np.zeros(shape, np.uint8)
    labels[valid] = np.asarray(classes, dtype=np.uint8)[owner[valid] - 1]
    return elevations, labels, valid


def build_ground(out, data, vertices, groups):
    east, north = WORLD.transform(*ANCHOR)
    extent = (east-650., north-650., east+650., north+650.)
    shape, grid = terrain_grid(extent, .5)
    source_height, labels, coverage = ground_from_mesh(vertices, groups, shape, grid, east, north)
    if coverage.mean() < .5:
        raise ValueError("London ground coverage is incomplete")
    dsm = data / "taipei-dsm30-ellipsoid.tif"
    imagery = data / "taipei-sentinel2-20240214-rgb10.tif"
    background = sample_raster(dsm, shape, grid, (1,))[0]
    color = sample_raster(imagery, shape, grid, (1, 2, 3))
    x = grid.c + (np.arange(shape[1]) + .5) * grid.a - east
    z = north - grid.f - (np.arange(shape[0]) + .5) * grid.e
    distance = np.maximum(abs(x[None, :]), abs(z[:, None]))
    edge = coverage & (distance > 446.) & (labels != GROUND_CLASSES.index("WATER"))
    offset = float(np.median(background[edge] - source_height[edge]))
    near = distance < 576.
    nearest_ground = distance_transform_edt(~coverage, return_distances=False, return_indices=True)
    source_height[near] = source_height[tuple(nearest_ground[:, near])]
    labels[near] = labels[tuple(nearest_ground[:, near])]
    weight = np.clip((576. - distance) / 76., 0., 1.)
    weight = (weight*weight*(3.-2.*weight)).astype(np.float32)
    elevation = background + (source_height + offset - background) * weight
    palette = np.asarray(GROUND_COLORS, np.float32)[labels].transpose((2, 0, 1))
    color += (palette - color) * weight
    write_raster(out/"city-height.tif", elevation[None, :], grid)
    write_raster(out/"city-color.tif", color.clip(0, 255).astype(np.uint8), grid)
    return offset, float(elevation.min())


def write_obj(path, triangles, position, normals):
    used = np.unique(np.concatenate([rows[:, :3].ravel() for rows in triangles.values()]))
    normal_ids = np.unique(np.concatenate([rows[:, 3:].ravel() for rows in triangles.values()]))
    normal_ids = normal_ids[normal_ids >= 0]
    with path.open("w") as out:
        out.write("mtllib london.mtl\n")
        np.savetxt(out, position[used], fmt="v %.6f %.6f %.6f")
        np.savetxt(out, normals[normal_ids], fmt="vn %.6f %.6f %.6f")
        for material, rows in sorted(triangles.items()):
            v = np.searchsorted(used, rows[:, :3]) + 1
            n = np.searchsorted(normal_ids, rows[:, 3:]) + 1
            out.write(f"usemtl {material}\n")
            for vi, ni, original in zip(v, n, rows[:, 3:]):
                corners = (f"{i}//{j}" if index >= 0 else str(i) for i, j, index in zip(vi, ni, original))
                out.write("f " + " ".join(corners) + "\n")


def building_tiles(out, source, vertices, normals, groups, offset):
    east, north = WORLD.transform(*ANCHOR)
    local = local_frame(*ANCHOR)
    position = local(east + vertices[:, 0], north - vertices[:, 2], vertices[:, 1] + offset)
    # Rotate source normals from grid north to the same local chart as positions.
    axes = local(np.array([east, east+1., east]), np.array([north, north, north-1.]), np.zeros(3))
    orientation = np.vstack((axes[1]-axes[0], [0., 1., 0.], axes[2]-axes[0]))
    orientation /= np.linalg.norm(orientation, axis=1)[:, None]
    normals = normals @ orientation
    tiles = defaultdict(lambda: defaultdict(list))
    for (kind, material), faces in groups.items():
        if kind in GROUND_CLASSES:
            continue
        centre = vertices[faces[:, :3]].mean(axis=1)
        coordinates = np.clip(np.floor((centre[:, [0, 2]]+500.)/125.).astype(int), 0, 7)
        keys = coordinates[:, 0] + 8*coordinates[:, 1]
        for key in np.unique(keys):
            tiles[int(key)][material].append(faces[keys == key])

    assets = out/"blocks"
    assets.mkdir(exist_ok=True)
    material = source.with_suffix(".mtl")
    (assets/"london.mtl").write_bytes(material.read_bytes())
    objects = []
    for key, layer in sorted(tiles.items()):
        identifier = f"london-block-{key%8}-{key//8}"
        path = assets/f"{identifier}.obj"
        write_obj(path, {name: np.concatenate(arrays) for name, arrays in layer.items()}, position, normals)
        objects.append({"id": identifier, "role": "structure", "source": {
            "type": "mesh", "path": str(path.relative_to(out)), "voxel_size_m": 2.5,
            "surface_detail": "source_clipped", "fill_interior": False, "import_workers": 2},
            "physics": {"motion": "static", "support": "none", "fracture": False}})
    return objects


def build(source, data, out):
    if source.name != "TQ3280_HD_SAMPLE_ZERO.obj":
        raise ValueError("this compiler expects the publisher's Level 3 sample OBJ")
    out.mkdir(parents=True, exist_ok=True)
    vertices, normals, groups = read_obj(source)
    offset, minimum = build_ground(out, data, vertices, groups)
    buildings = building_tiles(out, source, vertices, normals, groups, offset)
    context = ROOT/"config/earth/taipei-urban-context.map.json"
    dump(out/"city.map.json", {
        "schema": "vsgraysim.earth.map", "version": 1, "name": "AccuCities TQ3280 · relocated test",
        "earth": {"strict": True, "vertical_datum": "ellipsoidal", "data_provenance": {
            "city_source": ASSET_ORIGIN, "ground_style": "publisher terrain, roads and water with categorical colors",
            "edge_source": "Taipei GLO-30 DSM and Sentinel-2B", "licence": ASSET_LICENSE}},
        "layers": [{"type": "GDALElevation", "name": "AccuCities survey terrain", "uri": "city-height.tif"},
                   {"type": "GDALImage", "name": "AccuCities ground classes", "uri": "city-color.tif"}],
    })
    terrain = {"id": "london-ground", "role": "terrain", "source": {
        "type": "earth", "map": "city.map.json", "mode": "hd", "cell_size_m": 4.,
        "bottom_m": 4*math.floor((minimum-5.)/4.), "voxel_surface": "smooth", "hd_subdivisions": 2,
        "earth": {"coverage": {"min_x": -600, "max_x": 600, "min_z": -600, "max_z": 600},
                  "grid_size": 601, "imagery_size": 1200, "strict": True}}}
    scene = {"format": "voxel-scene-v1", "fixed_step_seconds": .02,
             "geo_anchor": {"lat": ANCHOR[1], "lon": ANCHOR[0], "alt": 0.},
             "utc_origin": {"year": 2026, "month": 9, "day": 10, "hours_utc": 2.},
             "loading": {"workers": 3, "target_jobs": 2}}
    dump(out/"city.vscene.json", {**scene, "objects": [terrain, *buildings]})
    dump(out/"baseline.vscene.json", {**scene, "objects": [
        {**terrain, "source": {**terrain["source"], "map": str(context)}}
    ]})
    aerial = {"eye_m": [585, 505+offset, 810], "target_m": [-40, 11+offset, -82]}
    for name, eye, target, sample in (
        ("aerial", aerial["eye_m"], aerial["target_m"], "city"),
        ("aerial-baseline", aerial["eye_m"], aerial["target_m"], "baseline"),
        ("river", [-67, 86+offset, -18], [200, 30+offset, 230], "city"),
        ("street", [300, 16+offset, 299], [125, 16+offset, 175], "city")):
        dump(out/f"{name}.vtopic.json", {
            "format": "earth-scene-topic-v1", "name": "AccuCities 3D London · Taipei import test",
            "scene": f"{sample}.vscene.json", "earth_map": str(context), "paused": True,
            "camera": {"eye_m": eye, "target_m": target},
            "sky": {"show_atmosphere": True, "time_scale": 1.}, "clouds": {"cover": .20},
        })
    dump(out/"import-report.json", {
        "source": ASSET_ORIGIN, "license": ASSET_LICENSE, "attribution": "3D London © AccuCities",
        "area_m": [1000, 1000], "city_blocks": len(buildings),
        "asset_height_offset_m": offset, "surface_unit_to_m": .01,
        "source_triangle_counts": {name: sum(len(faces) for (layer, _), faces in groups.items() if name == layer)
                                   for name in sorted({layer for layer, _ in groups})},
        "changes": "relocated to the Taipei test area, partitioned and voxelized; ground classified by source layers",
        "photography_textures": False,
    })


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--data-root", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    arguments = parser.parse_args()
    build(arguments.source.resolve(), arguments.data_root.resolve(), arguments.out.resolve())
