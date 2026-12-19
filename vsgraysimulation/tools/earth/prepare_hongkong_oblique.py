#!/usr/bin/env python3
"""Crop official Hong Kong Planning Department Altizure OBJ tiles for native rendering.

Requires numpy, Pillow and pyproj. Inputs are local ZIP files from the DATA.GOV.HK OBJ
index. The crop retains the original texture files, UVs and photographed mesh.
"""
import argparse
from array import array
from collections import defaultdict
import csv
from hashlib import sha256
import json
import math
from pathlib import Path, PurePosixPath
import shutil
import tempfile
import zipfile

import numpy as np
from PIL import Image
from pyproj import Geod, Transformer

SOURCE_PAGE = "https://data.gov.hk/en-data/dataset/hk-pland-pland1-3d-photo-realistic-model"
TERMS_URL = "https://data.gov.hk/en/terms-and-conditions"
CREDIT = "© Government of the Hong Kong Special Administrative Region, Planning Department, DATA.GOV.HK"
SOURCE_CRS = 2326
MAX_ARCHIVE_BYTES = 600_000_000


def fingerprint(path):
    digest = sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def open_tile(archive, bounds):
    members = [i.filename for i in archive.infolist() if not i.is_dir()]
    if sum(i.file_size for i in archive.infolist()) > MAX_ARCHIVE_BYTES:
        raise ValueError("tile archive exceeds its uncompressed size limit")
    if any(PurePosixPath(n).is_absolute() or ".." in PurePosixPath(n).parts or "\\" in n for n in members):
        raise ValueError("archive contains non-local paths")
    metadata, = [n for n in members if PurePosixPath(n).name == "config.json"]
    source, = [n for n in members if n.endswith(".obj")]
    mtl, = [n for n in members if n.endswith(".mtl")]
    if len({PurePosixPath(p).parent for p in (metadata, source, mtl)}) != 1:
        raise ValueError("mesh, material and transform must share a directory")
    config = json.loads(archive.read(metadata))
    transform = np.asarray(config["model_transform"], dtype=np.float64)
    if (transform.shape != (4, 4) or not np.isfinite(transform).all() or
        not np.allclose(transform[:, :3], np.eye(4)[:, :3]) or transform[3, 3] != 1):
        raise ValueError("this Altizure tile requires an unsupported coordinate transform")

    positions, uv = [], []
    materials = {}
    active = None
    with archive.open(source) as stream:
        for line in stream:
            name, _, data = line.strip().partition(b" ")
            if name == b"v":
                positions.append(tuple(map(float, data.split())))
            elif name == b"vt":
                uv.append(tuple(map(float, data.split()[:2])))
            elif name == b"usemtl":
                active = data.decode("utf-8")
                materials.setdefault(active, array("i"))
            elif name == b"mtllib" and data.decode("utf-8") != PurePosixPath(mtl).name:
                raise ValueError("unexpected source material library")
            elif name == b"f":
                corners = [tuple(map(int, corner.split(b"/"))) for corner in data.split()]
                if active is None or len(corners) != 3 or any(
                    len(corner) != 2 or not (0 < corner[0] <= len(positions) and 0 < corner[1] <= len(uv))
                    for corner in corners
                ):
                    raise ValueError("expected textured triangular Altizure OBJ faces with positive indices")
                materials[active].extend((value - 1 for corner in corners for value in corner))
    points = np.asarray(positions, dtype=np.float64) + transform[:3, 3]
    texcoords = np.asarray(uv, dtype=np.float64)
    if (points.ndim != 2 or points.shape[1] != 3 or texcoords.ndim != 2 or texcoords.shape[1] != 2 or
        not (np.isfinite(points).all() and np.isfinite(texcoords).all())):
        raise ValueError("unexpected numerical vertex data")
    observed = np.concatenate((points[:, :2].min(axis=0), points[:, :2].max(axis=0)))
    if np.max(np.abs(observed - bounds)) > 0.5:
        raise ValueError(f"mesh transform disagrees with the official index: {observed.tolist()} vs {bounds}")
    return config, mtl, points, texcoords, materials


def clip_plane(polygon, axis, limit, keep_upper):
    if not polygon:
        return polygon
    clipped = []
    previous = polygon[-1]
    for current in polygon:
        previous_in = (previous[axis] >= limit) if keep_upper else (previous[axis] <= limit)
        current_in = (current[axis] >= limit) if keep_upper else (current[axis] <= limit)
        if previous_in != current_in:
            blend = (limit - previous[axis]) / (current[axis] - previous[axis])
            point = [a + blend * (b - a) for a, b in zip(previous, current)]
            point[axis] = limit
            clipped.append(tuple(point))
        if current_in:
            clipped.append(current)
        previous = current
    return clipped


def nonzero_triangle(vertices):
    a, b, c = vertices
    if a == b or b == c or a == c:
        return False
    ux, uy, uz = (b[i] - a[i] for i in range(3))
    vx, vy, vz = (c[i] - a[i] for i in range(3))
    return max(abs(uy * vz - uz * vy), abs(uz * vx - ux * vz), abs(ux * vy - uy * vx)) > 1e-10


def clip_geometry(points, texcoords, materials, bounds, center):
    # Store position and texture indices separately, retaining shared vertex
    # positions across UV charts. Source Z heights are preserved in metres.
    vertices, uv, faces = {}, {}, defaultdict(lambda: array("I"))
    source_positions = points.tolist()
    source_uv = texcoords.tolist()
    min_e, min_n, max_e, max_n = bounds
    planes = ((0, min_e, True), (0, max_e, False), (1, min_n, True), (1, max_n, False))
    for name, source in materials.items():
        source = np.frombuffer(source, dtype=np.int32).reshape(-1, 3, 2)
        xy = points[source[:, :, 0], :2]
        low, high = xy.min(axis=1), xy.max(axis=1)
        overlap = ((high[:, 0] >= min_e) & (high[:, 1] >= min_n) &
                   (low[:, 0] <= max_e) & (low[:, 1] <= max_n))
        extends = ((low[:, 0] < min_e) | (low[:, 1] < min_n) |
                   (high[:, 0] > max_e) | (high[:, 1] > max_n))
        for face, extend in zip(source[overlap].tolist(), extends[overlap], strict=True):
            polygon = [(*source_positions[pi], *source_uv[ti]) for pi, ti in face]
            if extend:
                for axis, limit, keep_upper in planes:
                    polygon = clip_plane(polygon, axis, limit, keep_upper)
            positions = [(round(e - center[0], 6), round(h, 6), round(center[1] - n, 6))
                         for e, n, h, _, _ in polygon]
            coords = [(round(u, 9), round(v, 9)) for _, _, _, u, v in polygon]
            for i in range(1, len(positions) - 1):
                corners = (0, i, i + 1)
                if nonzero_triangle([positions[j] for j in corners]):
                    for j in corners:
                        vertex = vertices.setdefault(positions[j], len(vertices) + 1)
                        texel = uv.setdefault(coords[j], len(uv) + 1)
                        faces[name].extend((vertex, texel))
    return vertices, uv, faces


def copy_materials(archive, member, directory, material_names, maximum_texture_edge):
    mtl = archive.read(member).decode("utf-8")
    parent = PurePosixPath(member).parent
    active = None
    lines, textures, available = [], {}, set()
    for line in mtl.splitlines():
        directive = line.strip().split(maxsplit=1)
        if directive and directive[0] == "newmtl":
            active = directive[1]
            available.add(active)
        if active is not None and active not in material_names:
            continue
        lines.append(line)
        if directive and directive[0].startswith("map_"):
            texture = directive[1]
            local = PurePosixPath(texture)
            if local.name != texture or texture in (".", "..") or "\\" in texture:
                raise ValueError("expected same-directory material texture")
            if texture in textures:
                continue
            with archive.open((parent / local).as_posix()) as source, (directory / texture).open("wb") as output:
                shutil.copyfileobj(source, output)
            path = directory / texture
            with Image.open(path) as image:
                source_extent = image.size
                if maximum_texture_edge and max(source_extent) > maximum_texture_edge:
                    image_format = image.format
                    image.thumbnail((maximum_texture_edge, maximum_texture_edge), Image.Resampling.LANCZOS)
                    image.save(path, format=image_format, quality=94, subsampling=0)
                textures[texture] = {"file": texture, "source_px": source_extent, "prepared_px": image.size}
    if not set(material_names).issubset(available):
        raise ValueError("source mesh references a missing material")
    name = PurePosixPath(member).name
    (directory / name).write_text("\n".join(lines) + "\n", encoding="utf-8")
    return name, list(textures.values())


def save_mesh(output, material, vertices, uv, faces):
    with output.open("w", encoding="utf-8") as mesh:
        mesh.write(f"# {CREDIT}\n# Spatial crop and native axis conversion\nmtllib {material}\n")
        mesh.writelines(f"v {x:.6f} {y:.6f} {z:.6f}\n" for x, y, z in vertices)
        mesh.writelines(f"vt {u:.9f} {v:.9f}\n" for u, v in uv)
        for name, values in faces.items():
            mesh.write(f"usemtl {name}\n")
            corners = iter(values)
            for a, au, b, bu, c, cu in zip(*(corners,) * 6, strict=True):
                mesh.write(f"f {a}/{au} {b}/{bu} {c}/{cu}\n")


def reference_frame(center, height):
    to_geographic = Transformer.from_crs(SOURCE_CRS, 4326, always_xy=True, allow_ballpark=False)
    lon, lat = to_geographic.transform(*center)
    end_lon, end_lat = to_geographic.transform(center[0], center[1] + 100.)
    heading = Geod(ellps="WGS84").inv(lon, lat, end_lon, end_lat)[0]
    return [lat, lon, height, heading]


def generate(args, staging):
    min_e, min_n, max_e, max_n = args.bounds_hkgrid
    center = ((min_e + max_e) / 2., (min_n + max_n) / 2.)
    assets, records = [], []
    with args.index.open(encoding="utf-16") as stream:
        index = {r["GRID_NAME"].casefold(): r for r in csv.DictReader(stream, delimiter="\t")}
    for path in args.tiles:
        key = path.stem.removesuffix("_OBJ")
        row = index[key.casefold()]
        source_bounds = [float(row[n]) for n in ("MIN_X", "MIN_Y", "MAX_X", "MAX_Y")]
        bounds = (max(min_e, source_bounds[0]), max(min_n, source_bounds[1]),
                  min(max_e, source_bounds[2]), min(max_n, source_bounds[3]))
        if bounds[0] >= bounds[2] or bounds[1] >= bounds[3]:
            continue
        if any(max(bounds[0], e0) < min(bounds[2], e1) - .001 and
               max(bounds[1], n0) < min(bounds[3], n1) - .001
               for e0, n0, e1, n1 in (tile["cropped_bounds_hkgrid_m"] for tile in records)):
            raise ValueError("the supplied official windows overlap inside the crop")
        with zipfile.ZipFile(path) as archive:
            config, mtl, points, uv, materials = open_tile(archive, source_bounds)
            vertices, texcoords, faces = clip_geometry(points, uv, materials, bounds, center)
            if not vertices or not faces:
                raise ValueError(f"{key} contains no complete surface in its indexed intersection")
            directory = staging / key
            directory.mkdir()
            material, textures = copy_materials(archive, mtl, directory, faces, args.maximum_texture_edge)
            save_mesh(directory / "crop.obj", material, vertices, texcoords, faces)
            vertex_array = np.asarray(list(vertices))
            minimum, maximum = vertex_array.min(axis=0), vertex_array.max(axis=0)
            grid = [math.ceil(float(r) / args.voxel_cell_m) + 3 for r in maximum - minimum]
            if max(grid) > 512 or math.prod(grid) > 4_000_000:
                raise ValueError(f"{key} needs {grid} voxel cells, select a smaller crop or a larger cell")
            records.append({
                "tile": key, "url": row["FILE_URL"], "archive_sha256": fingerprint(path),
                "source_revision": row["MODI_DATE"], "source_gsd_m": config.get("gsd"),
                "transform": config["model_transform"], "bounds_hkgrid_m": source_bounds,
                "cropped_bounds_hkgrid_m": list(bounds),
                "local_min_m": minimum.tolist(), "local_max_m": maximum.tolist(),
                "vertices": len(vertices), "triangles": sum(len(v) for v in faces.values()) // 6,
                "estimated_voxel_grid": grid, "textures": textures,
            })
        assets.append({"id": f"reality-{len(assets) + 1}", "path": f"{key}/crop.obj",
                       "voxel_cell_m": args.voxel_cell_m, "visual_subdivision": args.visual_subdivision})
    if not assets:
        raise ValueError("no indexed textured tile overlaps the crop")
    coverage = sum((row["cropped_bounds_hkgrid_m"][2] - row["cropped_bounds_hkgrid_m"][0]) *
                   (row["cropped_bounds_hkgrid_m"][3] - row["cropped_bounds_hkgrid_m"][1]) for row in records)
    if not math.isclose(coverage, (max_e - min_e) * (max_n - min_n), abs_tol=.01):
        raise ValueError("provided official tiles do not give complete rectangular map-index coverage")
    manifest = {
        "format": "vsgraysim-oblique-patch-v1",
        "source_id": "hong-kong-pland-repulse-bay",
        "source": SOURCE_PAGE,
        "source_terms": TERMS_URL,
        "attribution": CREDIT,
        "horizontal_crs": "EPSG:2326",
        "texture_edge_cap_px": args.maximum_texture_edge or None,
        "vertical_registration": {"scene_anchor_ellipsoid_m": args.anchor_ellipsoid_m,
                                  "source_height": args.vertical_note,
                                  "grid_tie": "local rigid grid alignment to WGS84 project anchor"},
        "bounds_hkgrid_m": args.bounds_hkgrid,
        "bounds_xz_m": [min_e - center[0], center[1] - max_n, max_e - center[0], center[1] - min_n],
        "anchor": reference_frame(center, args.anchor_ellipsoid_m),
        "assets": assets, "tiles": records,
    }
    (staging / "sample.json").write_text(json.dumps(manifest, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--index", type=Path, required=True, help="official GridIdx_OBJ.csv")
    parser.add_argument("--bounds-hkgrid", type=float, nargs=4, default=(838125, 810875, 838375, 811125),
                        metavar=("MIN_E", "MIN_N", "MAX_E", "MAX_N"))
    parser.add_argument("--anchor-ellipsoid-m", required=True, type=float)
    parser.add_argument("--vertical-note", required=True)
    parser.add_argument("--voxel-cell-m", type=float, default=1.)
    parser.add_argument("--visual-subdivision", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--maximum-texture-edge", type=int, choices=(0, 2048, 4096), default=0,
                        help="optional texture cap for validation on a bounded GPU (0 preserves original files)")
    parser.add_argument("tiles", type=Path, nargs="+")
    args = parser.parse_args()
    x0, y0, x1, y1 = args.bounds_hkgrid
    if (not 0 < x1 - x0 <= 500 or not 0 < y1 - y0 <= 500 or not .25 <= args.voxel_cell_m <= 10 or
        not math.isfinite(args.anchor_ellipsoid_m) or not args.vertical_note.strip() or
        len({p.stem.casefold() for p in args.tiles}) != len(args.tiles)):
        parser.error("requires valid local crop, explicit vertical tie and unique input tiles")
    args.out = args.out.resolve()
    if args.out.exists():
        parser.error(f"output already exists: {args.out}")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".hong-kong-", dir=args.out.parent) as tmp:
        staging = Path(tmp) / "sample"
        staging.mkdir()
        manifest = generate(args, staging)
        staging.rename(args.out)
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
