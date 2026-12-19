#!/usr/bin/env python3
"""Build a georeferenced, tiled voxel scene from the local TB urban OBJ."""
import argparse
from array import array
from collections import defaultdict
import math
from pathlib import Path
import re

import numpy as np
from PIL import Image
from scipy.interpolate import LinearNDInterpolator
from scipy.ndimage import map_coordinates

from build_taipei_urban import (GEOGRAPHIC, ROOT, dump, local_frame, sample_raster,
                               terrain_grid, write_raster)


# Published with the local asset in 模型中心点经纬度.txt.
ORIGIN_EAST = 349850.265600
ORIGIN_NORTH = 2770231.500000


def read_materials(root):
    text = (root / "TB.mtl").read_text(errors="replace")
    materials = {}
    for block in re.split(r"(?m)^newmtl\s+", text)[1:]:
        name, _, body = block.partition("\n")
        color = re.search(r"(?m)^\s*Kd\s+(.*)$", body)
        image = re.search(r"(?m)^\s*map_Kd\s+(.*)$", body)
        materials[name.strip()] = (
            color[1].strip() if color else "1 1 1",
            root / image[1].strip() if image else None,
        )
    return materials


def read_tiles(path, materials, center, span, tile_size):
    vertices, coords, normals = array("d"), array("f"), array("f")
    tiles, imagery = defaultdict(list), defaultdict(list)
    east, south = center
    half = span / 2
    ground_margin = half + 145
    last_tile = math.ceil(span / tile_size) - 1
    material = ""
    with path.open("rb") as stream:
        for line in stream:
            kind, _, body = line.lstrip().partition(b" ")
            if kind == b"v":
                vertices.extend(map(float, body.split()))
            elif kind == b"vt":
                coords.extend(map(float, body.split()[:2]))
            elif kind == b"vn":
                normals.extend(map(float, body.split()))
            elif kind == b"usemtl":
                material = body.strip().decode("ascii")
            elif kind == b"f":
                face = body.split()
                vertex = [int(item.split(b"/", 1)[0]) - 1 for item in face]
                x = sum(vertices[v * 3] for v in vertex) / len(face)
                z = sum(vertices[v * 3 + 2] for v in vertex) / len(face)
                image = materials.get(material, (None, None))[1]
                is_ground = image and "_imagery." in image.name
                if abs(x - east) > ground_margin or abs(z - south) > ground_margin:
                    continue
                if is_ground:
                    target = imagery[material]
                elif abs(x - east) <= half and abs(z - south) <= half:
                    key = (min(last_tile, math.floor((x - east + half) / tile_size)),
                           min(last_tile, math.floor((z - south + half) / tile_size)))
                    target = tiles[key]
                else:
                    continue
                corners = [tuple(int(index) - 1 if index else None
                                 for index in item.split(b"/")) for item in face]
                target.append((material, corners))
    unpack = lambda values, size: np.asarray(values).reshape(-1, size)
    return unpack(vertices, 3), unpack(coords, 2), unpack(normals, 3), tiles, imagery


def surface_maps(directory, args, materials, vertices, uv, imagery):
    """Use the TB UVs for color and the configured new DSM for ground height."""
    dsm = args.data_root / "taipei-dsm30-ellipsoid.tif"
    sentinel = args.data_root / "taipei-sentinel2-20240214-rgb10.tif"
    east, south = args.center
    margin = args.span / 2 + 100.
    extent = (ORIGIN_EAST + east - margin, ORIGIN_NORTH - south - margin,
              ORIGIN_EAST + east + margin, ORIGIN_NORTH - south + margin)
    shape, transform = terrain_grid(extent, args.texel)
    color = sample_raster(sentinel, shape, transform, (1, 2, 3))
    context_color = color.copy()
    x = transform.c + (np.arange(shape[1]) + .5) * transform.a - ORIGIN_EAST
    z = ORIGIN_NORTH - (transform.f + (np.arange(shape[0]) + .5) * transform.e)
    ground_points = set()
    imagery_coverage = np.zeros(shape, dtype=bool)
    for material, faces in imagery.items():
        corners = sorted({corner[:2] for _, face in faces for corner in face})
        index = np.asarray(corners, dtype=int)
        ground_points.update(index[:, 0])
        xyz = vertices[index[:, 0]]
        mapping, _, _, _ = np.linalg.lstsq(
            np.column_stack((xyz[:, 0], xyz[:, 2], np.ones(len(index)))),
            uv[index[:, 1]], rcond=None)
        tolerance = np.max(np.abs(
            np.column_stack((xyz[:, 0], xyz[:, 2], np.ones(len(index)))) @ mapping - uv[index[:, 1]]))
        if tolerance > .003:
            raise ValueError(f"TB imagery UVs are not affine for {material}: {tolerance:.4f}")
        u = mapping[0, 0] * x[None, :] + mapping[1, 0] * z[:, None] + mapping[2, 0]
        v = mapping[0, 1] * x[None, :] + mapping[1, 1] * z[:, None] + mapping[2, 1]
        selected = (u >= 0) & (u <= 1) & (v >= 0) & (v <= 1)
        if not np.any(selected):
            continue
        texture = np.asarray(Image.open(materials[material][1]).convert("RGB"))
        image_y = (1 - v[selected]) * (texture.shape[0] - 1)
        image_x = u[selected] * (texture.shape[1] - 1)
        for channel in range(3):
            color[channel][selected] = map_coordinates(texture[..., channel], (image_y, image_x),
                                                       order=1, mode="nearest")
        imagery_coverage |= selected
    # Match the district's low-frequency color to the enclosing satellite view
    # while retaining the sharper road and yard edges in the TB texture.
    shared = imagery_coverage[::8, ::8]
    if not np.any(shared):
        raise ValueError("TB imagery has no usable samples in the requested district")
    for channel in range(3):
        source = np.percentile(color[channel, ::8, ::8][shared], [15, 50, 85])
        target = np.percentile(context_color[channel, ::8, ::8][shared], [15, 50, 85])
        slope = np.clip((target[2] - target[0]) / max(1., source[2] - source[0]), .72, 1.30)
        matched = (color[channel] - source[1]) * slope + target[1]
        color[channel] = .45 * color[channel] + .55 * matched
    edge_distance = args.span / 2 - np.maximum(abs(x[None, :] - east), abs(z[:, None] - south))
    weight = np.clip((edge_distance - 18.) / 105., 0., 1.)
    weight = weight * weight * (3 - 2 * weight) * imagery_coverage
    color = context_color + (color - context_color) * weight
    write_raster(directory / "city-ground-color.tif", color.clip(0, 255).astype(np.uint8), transform)

    grid, dsm_transform = terrain_grid(extent, 4.)
    elevation = sample_raster(dsm, grid, dsm_transform, (1,))[0]
    ground = vertices[sorted(ground_points)]
    planar, unique = np.unique(ground[:, (0, 2)], axis=0, return_index=True)
    source_height = LinearNDInterpolator(planar, ground[unique, 1])
    return (dsm, source_height, elevation, dsm_transform, float(imagery_coverage.mean()))


def build_tile(path, faces, vertices, texcoords, normals, materials, project, correction):
    positions = sorted({corner[0] for _, face in faces for corner in face})
    uv_ids = sorted({corner[1] for _, face in faces for corner in face if corner[1] is not None})
    normal_ids = sorted({corner[2] for _, face in faces for corner in face if corner[2] is not None})
    xyz = vertices[positions].copy()
    xyz[:, 1] += correction(xyz[:, 0], xyz[:, 2])
    points = project(ORIGIN_EAST + xyz[:, 0], ORIGIN_NORTH - xyz[:, 2], xyz[:, 1])
    material_path = path.with_suffix(".mtl")
    with material_path.open("w") as output:
        for material in sorted({material for material, _ in faces}):
            color, image = materials.get(material, ("1 1 1", None))
            output.write(f"newmtl {material}\nKd {color}\nillum 2\n")
            if image and image.is_file():
                output.write(f"map_Kd {image}\n")
    with path.open("w") as output:
        output.write(f"mtllib {material_path.name}\n")
        np.savetxt(output, points, fmt="v %.5f %.5f %.5f")
        np.savetxt(output, texcoords[uv_ids], fmt="vt %.8f %.8f")
        np.savetxt(output, normals[normal_ids], fmt="vn %.7f %.7f %.7f")
        lookup = [{original: target for target, original in enumerate(ids, 1)}
                  for ids in (positions, uv_ids, normal_ids)]
        active = None
        for material, face in faces:
            if active != material:
                output.write(f"usemtl {material}\n")
                active = material
            encoded = ("/".join(str(lookup[i][index]) if index is not None else ""
                                for i, index in enumerate(corner)) for corner in face)
            output.write("f " + " ".join(encoded) + "\n")
    return points.min(axis=0).tolist(), points.max(axis=0).tolist()


def build(args):
    directory = args.out.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    # OBJ files are derived from the local TB asset and retain its textures.
    models = directory / "tiles"
    models.mkdir(exist_ok=True)
    root = args.asset.resolve()
    materials = read_materials(root)
    vertices, texcoords, normals, tiles, imagery = read_tiles(
        root / "TB.obj", materials, args.center, args.span, args.tile)
    if not tiles or not imagery:
        raise ValueError("selected city window has no buildings or ground imagery")
    dsm, source_height, elevation, transform, color_coverage = surface_maps(
        directory, args, materials, vertices, texcoords, imagery)

    def ground_correction(east, south):
        col, row = (~transform) * (ORIGIN_EAST + east, ORIGIN_NORTH - south)
        current = map_coordinates(elevation, (row - .5, col - .5), order=1, mode="nearest")
        original = source_height(east, south)
        if not np.isfinite(original).all():
            raise ValueError("building tile extends outside the TB ground reference")
        return current - original

    lon, lat = GEOGRAPHIC.transform(ORIGIN_EAST + args.center[0], ORIGIN_NORTH - args.center[1])
    project = local_frame(lon, lat)
    background = ROOT / "config/earth/taipei-urban-context.map.json"
    earth = {"strict": True, "vertical_datum": "ellipsoidal"}
    dump(directory / "city.map.json", {
        "schema": "vsgraysim.earth.map", "version": 1, "name": "Taipei TB urban ground",
        "earth": earth,
        "layers": [{"type": "GDALElevation", "name": "Taipei Copernicus GLO-30 elevation",
                    "uri": str(dsm.resolve())},
                   {"type": "GDALImage", "name": "Local TB ground imagery with Sentinel-2B fallback",
                    "uri": "city-ground-color.tif"}],
    })
    half = args.span / 2
    terrain = {
        "id": "city-ground", "role": "terrain",
        "source": {"type": "earth", "map": "city.map.json", "mode": "hd", "cell_size_m": 4.,
                   "bottom_m": float(math.floor((float(elevation.min()) - 7) / 4) * 4),
                   "earth": {"coverage": {"min_x": -half, "max_x": half, "min_z": -half, "max_z": half},
                             "grid_size": args.span // 4 + 1,
                             "imagery_size": min(2048, args.span), "strict": True},
                   "voxel_surface": "smooth", "hd_subdivisions": 1},
    }
    config = {"format": "voxel-scene-v1", "fixed_step_seconds": .02,
              "geo_anchor": {"lat": lat, "lon": lon, "alt": 0.},
              "utc_origin": {"year": 2026, "month": 9, "day": 10, "hours_utc": 2.},
              "loading": {"workers": 3, "target_jobs": 2}}
    objects, records = [], []
    for (column, row), faces in sorted(tiles.items()):
        identifier = f"tb-buildings-{column:02d}-{row:02d}"
        path = models / f"{identifier}.obj"
        bounds = build_tile(path, faces, vertices, texcoords, normals, materials, project, ground_correction)
        objects.append({"id": identifier, "role": "structure",
                        "source": {"type": "mesh", "path": str(path.relative_to(directory)),
                                   "voxel_size_m": args.cell, "fill_interior": False,
                                   "surface_detail": "source_clipped", "import_workers": 2,
                                   "source_atlas_tile_texels": args.atlas_tile},
                        "physics": {"motion": "static", "support": "none", "fracture": False}})
        records.append({"id": identifier, "source_polygons": len(faces),
                        "triangles": sum(len(face) - 2 for _, face in faces), "bounds_m": bounds})
    dump(directory / "city.vscene.json", {**config, "objects": [terrain, *objects]})
    dump(directory / "baseline.vscene.json", {**config, "objects": [
        {**terrain, "source": {**terrain["source"], "map": str(background)}}
    ]})
    aerial = {"eye_m": [610, 525, 845], "target_m": [-50, 25, -125]}
    for basename, camera, scene in (("aerial", aerial, "city"), ("aerial-baseline", aerial, "baseline"),
                                    ("oblique", {"eye_m": [-346, 135, 340], "target_m": [60, 23, -207]}, "city"),
                                    ("street", {"eye_m": [-358, 41, -356], "target_m": [-98, 46, -345]}, "city")):
        dump(directory / f"{basename}.vtopic.json", {
            "format": "earth-scene-topic-v1", "name": "Taipei TB urban district",
            "scene": f"{scene}.vscene.json", "earth_map": str(background), "paused": True,
            "camera": camera, "sky": {"show_atmosphere": True, "time_scale": 1.0},
            "clouds": {"cover": .16},
        })
    dump(directory / "city-build.json", {
        "asset": str(root / "TB.obj"), "center_wgs84": [lon, lat], "span_m": args.span,
        "building_voxel_size_m": args.cell, "terrain_voxel_size_m": 4,
        "building_source_atlas_tile_texels": args.atlas_tile,
        "source_imagery_coverage_of_raster": color_coverage, "tiles": records,
        "source_triangles": sum(record["triangles"] for record in records),
        "vertical_registration": "new GLO-30 DSM minus local TB reference ground, interpolated",
        "building_source": "local textured TB mesh; geometry survey provenance unverified",
    })
    print(f"{len(objects)} voxel tiles, {sum(record['triangles'] for record in records):,} source triangles")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--asset", type=Path, default=ROOT / "models/TB")
    parser.add_argument("--data-root", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--center", type=float, nargs=2, metavar=("EAST", "SOUTH"), default=(0., 0.))
    parser.add_argument("--span", type=int, default=1536)
    parser.add_argument("--tile", type=int, default=256)
    parser.add_argument("--cell", type=float, default=3.2)
    parser.add_argument("--texel", type=float, default=1.)
    parser.add_argument("--atlas-tile", type=int, choices=range(4, 11), default=6)
    args = parser.parse_args()
    if not 256 <= args.span <= 2048 or args.span % 4 or args.tile < 32 or args.cell <= 0 or args.texel < .5:
        parser.error("span must be a multiple of 4 in [256, 2048]; tile >= 32, cell > 0, texel >= .5")
    build(args)


if __name__ == "__main__":
    main()
