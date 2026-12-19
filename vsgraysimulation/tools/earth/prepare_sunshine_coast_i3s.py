#!/usr/bin/env python3
"""Prepare the council's Coolum Beach aerial mesh for the native voxel renderer."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import hashlib
import io
import json
import math
from pathlib import Path
import struct
import tempfile

import numpy as np
from PIL import Image
from pyproj import Transformer
from pyproj.enums import TransformDirection

from prepare_nangang_i3s import (
    CORNERS, MAX_GEOMETRY, MAX_JPEG, axes, clip, fetch, fetch_json,
)


SERVICE = (
    "https://tiles-ap1.arcgis.com/YQyt7djuXN7rQyg4/arcgis/rest/services/"
    "3D_Regional_Model_Coolum_Beach/SceneServer/layers/0"
)
METADATA = (
    "https://www.arcgis.com/sharing/rest/content/items/"
    "0fd7e0aef70c4e8585a851b4d73cac2d/info/metadata/metadata.xml?format=default&output=html"
)
CREDIT = "Sunshine Coast Council (SCC 2019), CC BY 3.0 Australia"
MAX_NODE_INDEX = 100_000
MAX_INDEX_PAGES = 256


class Chart:
    def __init__(self, lat, lon, grid):
        geographic = Transformer.from_crs(7844, 7856, always_xy=True)
        east, north = geographic.transform(lon, lat, errcheck=True)
        self.transform = Transformer.from_pipeline(
            "+proj=pipeline +step +inv +proj=utm +zone=56 +south +ellps=GRS80 "
            f'+step +proj=vgridshift +grids="{grid}" +multiplier=1 '
            "+step +proj=cart +ellps=GRS80"
        )
        self.origin = np.array(self.transform.transform(east, north, 0, errcheck=True))
        geographic_3d = Transformer.from_crs(4936, 4937, always_xy=True)
        _, _, height = geographic_3d.transform(*self.origin, errcheck=True)
        self.anchor = [lat, lon, height, 0.]
        self.axes = axes(lon, lat)

    def local(self, coordinates):
        ecef = np.array(self.transform.transform(*coordinates.T, errcheck=True)).T
        if not np.isfinite(ecef).all():
            raise ValueError("AUSGeoid2020 transformation returned non-finite coordinates")
        return (ecef - self.origin) @ self.axes.T

    def projected_bounds(self, area):
        corners = np.array([[x, 0., z] for x in area[::2] for z in area[1::2]])
        ecef = corners @ self.axes + self.origin
        projected = np.array(self.transform.transform(
            *ecef.T, direction=TransformDirection.INVERSE, errcheck=True)).T[:, :2]
        return projected.min(axis=0) - 1., projected.max(axis=0) + 1.


def intersects(node, projected):
    center = np.asarray(node["obb"]["center"], dtype=float)
    half = np.asarray(node["obb"]["halfSize"], dtype=float)
    orientation = np.asarray(node["obb"]["quaternion"], dtype=float)
    if (center.shape != (3,) or half.shape != (3,) or orientation.shape != (4,)
            or not np.isfinite(np.r_[center, half, orientation]).all() or np.any(half < 0)):
        raise ValueError("invalid Coolum node bounds")
    norm = np.linalg.norm(orientation)
    if not .9 <= norm <= 1.1:
        raise ValueError("invalid Coolum node orientation")
    vector, scalar = orientation[:3] / norm, orientation[3] / norm
    corners = CORNERS * half
    crossed = 2 * np.cross(vector, corners)
    positions = (center + corners + scalar * crossed + np.cross(vector, crossed))[:, :2]
    return np.all(positions.max(axis=0) >= projected[0]) and np.all(positions.min(axis=0) <= projected[1])


def index_nodes(metadata, projected, maximum_depth, maximum_tiles):
    page_size = metadata["nodePages"]["nodesPerPage"]
    if type(page_size) is not int or not 1 <= page_size <= 128:
        raise ValueError("unsupported Coolum node page size")
    pending, seen, pages, selected = [0], set(), {}, []
    depth = 0
    with ThreadPoolExecutor(max_workers=8) as pool:
        while pending:
            if depth > 24 or any(type(index) is not int or not 0 <= index < MAX_NODE_INDEX for index in pending):
                raise ValueError("Coolum index traversal exceeded its bounds")
            needed = sorted({index // page_size for index in pending} - pages.keys())
            if len(pages) + len(needed) > MAX_INDEX_PAGES:
                raise ValueError("Coolum index page budget exceeded, choose a smaller sample")
            for page, result in zip(needed, pool.map(fetch_json, (
                    f"{SERVICE}/nodepages/{page}" for page in needed))):
                pages[page] = result["nodes"]
            next_depth = []
            for index in pending:
                if index in seen:
                    raise ValueError("Coolum node hierarchy repeats a node")
                seen.add(index)
                page, row = divmod(index, page_size)
                node = pages[page][row]
                if node["index"] != index:
                    raise ValueError("Coolum node page has an invalid index")
                if not intersects(node, projected):
                    continue
                children = node.get("children", [])
                if children and (depth < maximum_depth or not node.get("mesh")):
                    next_depth.extend(children)
                elif node.get("mesh"):
                    if len(selected) == maximum_tiles:
                        raise ValueError("Coolum tile budget exceeded, choose a smaller window or lower detail")
                    selected.append(node)
            print(f"I3S depth {depth}: {len(next_depth)} intersecting children, {len(selected)} selected", flush=True)
            pending = next_depth
            depth += 1
    return selected, len(pages)


def validate_layer(metadata):
    sr = metadata["spatialReference"]
    if (sr.get("wkid"), sr.get("vcsWkid")) != (7856, 5711):
        raise ValueError("Coolum input requires GDA2020 / MGA56 with AHD elevations")
    store = metadata["store"]
    if (metadata["layerType"] != "IntegratedMesh" or store["version"] != "1.7"
            or store["normalReferenceFrame"] != "vertex-reference-frame"):
        raise ValueError("unsupported Coolum layer version or normal reference frame")
    fields = {"position": ("Float32", 3), "normal": ("Float32", 3), "uv0": ("Float32", 2),
              "color": ("UInt8", 4), "featureId": ("UInt64", 1), "faceRange": ("UInt32", 2)}
    for definition in metadata["geometryDefinitions"]:
        raw = definition["geometryBuffers"][0]
        if raw.get("offset") != 8 or set(raw) != {"offset", *fields} or any(
                (raw.get(key, {}).get("type"), raw.get(key, {}).get("component")) != value
                for key, value in fields.items()):
            raise ValueError("unsupported uncompressed Coolum vertex layout")


def tile(node, metadata, chart, area):
    mesh = node["mesh"]
    geometry, material = mesh["geometry"], mesh["material"]
    if any(type(item["resource"]) is not int or not 0 <= item["resource"] < MAX_NODE_INDEX
           for item in (geometry, material)):
        raise ValueError("invalid Coolum resource identifier")
    material_info = metadata["materialDefinitions"][material["definition"]]
    texture_set = material_info["pbrMetallicRoughness"]["baseColorTexture"]["textureSetDefinitionId"]
    if {"name": "0", "format": "jpg"} not in metadata["textureSetDefinitions"][texture_set]["formats"]:
        raise ValueError("Coolum source no longer publishes the selected JPEG format")
    data = fetch(f"{SERVICE}/nodes/{geometry['resource']}/geometries/0", MAX_GEOMETRY)
    if len(data) < 8:
        raise ValueError("invalid Coolum I3S geometry header")
    vertices, features = struct.unpack_from("<II", data)
    if (vertices != geometry["vertexCount"] or features != geometry["featureCount"] or vertices % 3
            or len(data) != 8 + 36 * vertices + 16 * features):
        raise ValueError("Coolum raw bytes disagree with the declared geometry layout")
    xyz = np.frombuffer(data, "<f4", vertices * 3, 8).reshape((-1, 3))
    normal = np.frombuffer(data, "<f4", vertices * 3, 8 + 12 * vertices).reshape((-1, 3))
    uv = np.frombuffer(data, "<f4", vertices * 2, 8 + 24 * vertices).reshape((-1, 2)).copy()
    if not all(np.isfinite(values).all() for values in (xyz, normal, uv)):
        raise ValueError("non-finite Coolum vertex attributes")
    center = np.asarray(node["obb"]["center"])
    origin = chart.local(center)
    position = chart.local(xyz + center)
    projected_basis = chart.local(center + np.eye(3)) - origin
    projected_basis /= np.linalg.norm(projected_basis, axis=1)[:, None]
    normal = normal @ projected_basis
    uv[:, 1] = 1.0 - uv[:, 1]
    triangles = clip(np.column_stack((position, normal, uv)).reshape((-1, 3, 8)), area)
    if not len(triangles):
        return None
    jpeg = fetch(f"{SERVICE}/nodes/{material['resource']}/textures/0", MAX_JPEG)
    with Image.open(io.BytesIO(jpeg)) as image:
        if image.format != "JPEG" or max(image.size) > 4096:
            raise ValueError("unsupported Coolum source texture")
        size = image.size
        image.verify()
    return triangles, jpeg, {"node": node["index"], "geometry_resource": geometry["resource"],
                             "texture_resource": material["resource"], "source_triangles": vertices // 3,
                             "clipped_triangles": len(triangles), "texture_px": list(size),
                             "geometry_sha256": hashlib.sha256(data).hexdigest(),
                             "jpeg_sha256": hashlib.sha256(jpeg).hexdigest()}


class AssetFile:
    def __init__(self, directory, stack):
        directory.mkdir()
        self.obj = stack.enter_context((directory / "reality.obj").open("w"))
        self.mtl = stack.enter_context((directory / "reality.mtl").open("w"))
        self.obj.write(f"# {CREDIT}\nmtllib reality.mtl\n")
        self.vertices = 0
        self.directory = directory

    def append(self, geometry, jpeg, info):
        name = f"tile_{info['node']}"
        (self.directory / f"{name}.jpg").write_bytes(jpeg)
        self.mtl.write(f"newmtl {name}\nKd 1 1 1\nKs 0 0 0\nPr 0.85\nd 1\nillum 1\nmap_Kd {name}.jpg\n\n")
        vertices = geometry.reshape((-1, 8))
        normals = vertices[:, 3:6]
        length = np.linalg.norm(normals, axis=1, keepdims=True)
        normals = np.where(length > 1.e-8, normals / np.maximum(length, 1.e-8), [0., 1., 0.])
        self.obj.write(f"o {name}\nusemtl {name}\n")
        for prefix, values in (("v", vertices[:, :3]), ("vt", vertices[:, 6:]), ("vn", normals)):
            np.savetxt(self.obj, values, fmt=prefix + " " + " ".join(["%.7f"] * values.shape[1]))
        for face in range(self.vertices + 1, self.vertices + 1 + len(vertices), 3):
            self.obj.write("f " + " ".join(f"{index}/{index}/{index}" for index in range(face, face + 3)) + "\n")
        self.vertices += len(vertices)


def build(args):
    chart = Chart(*args.center, args.ausgeoid2020.resolve(strict=True))
    area = np.asarray(args.bounds)
    metadata = fetch_json(SERVICE)
    validate_layer(metadata)
    selected, pages = index_nodes(metadata, chart.projected_bounds(area), args.max_depth, args.max_tiles)
    if not selected:
        raise ValueError("Coolum source has no intersection with the selected sample")
    summary = {
        "format": "vsgraysim-oblique-patch-v1", "source_id": "sunshine-coast-council-coolum-beach-2019",
        "source_url": SERVICE, "source_revision": metadata["version"], "source_attribution": CREDIT,
        "source_license": "https://creativecommons.org/licenses/by/3.0/au/", "source_metadata": METADATA,
        "source_horizontal_epsg": 7856, "source_vertical_epsg": 5711,
        "vertical_registration": "AHD to GDA2020 ellipsoidal height with AUSGeoid2020",
        "ausgeoid2020_sha256": hashlib.sha256(args.ausgeoid2020.read_bytes()).hexdigest(),
        "anchor": chart.anchor, "bounds_xz_m": args.bounds, "node_page_count": pages,
        "maximum_source_depth": args.max_depth,
        "selected_node_count": len(selected),
        "selected_source_triangles": sum(node["mesh"]["geometry"]["vertexCount"] // 3 for node in selected),
        "advertised_imagery_gsd_m": .02,
    }
    if args.inspect:
        print(json.dumps(summary, indent=2))
        return
    output = args.output.resolve()
    if output.exists():
        raise ValueError("choose a fresh Coolum output directory")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".coolum-", dir=output.parent) as temporary:
        work = Path(temporary) / "sample"
        work.mkdir()
        assets, tiles = {}, []
        low, high = np.full(3, np.inf), np.full(3, -np.inf)
        with ExitStack() as stack, ThreadPoolExecutor(max_workers=8) as pool:
            for base in range(0, len(selected), 8):
                batch = selected[base:base + 8]
                for result in pool.map(lambda node: tile(node, metadata, chart, area), batch):
                    if result is None:
                        continue
                    geometry, jpeg, info = result
                    coords = geometry[:, :, :3]
                    low = np.minimum(low, coords.min(axis=(0, 1)))
                    high = np.maximum(high, coords.max(axis=(0, 1)))
                    center = coords.mean(axis=(0, 1))[[0, 2]]
                    grid = np.floor((center - area[:2]) / args.asset_span).astype(int)
                    identifier = f"coolum-{grid[0]}-{grid[1]}"
                    if identifier not in assets:
                        assets[identifier] = AssetFile(work / identifier, stack)
                    assets[identifier].append(geometry, jpeg, info)
                    tiles.append(info)
                print(f"Downloaded and cropped {min(base + 8, len(selected))}/{len(selected)} I3S nodes", flush=True)
        if not tiles:
            raise ValueError("no textured geometry survived the Coolum crop")
        summary.update(
            assets=[{"id": key, "path": f"{key}/reality.obj", "voxel_cell_m": args.voxel_cell_m,
                     "visual_subdivision": args.visual_subdivision} for key in sorted(assets)],
            triangles=sum(info["clipped_triangles"] for info in tiles), textures=len(tiles),
            geometry_bounds_m=[low.tolist(), high.tolist()], tiles=tiles,
        )
        (work / "sample.json").write_text(json.dumps(summary, indent=2, allow_nan=False) + "\n")
        work.rename(output)
    print(f"{output}: {summary['triangles']:,} triangles, {len(tiles)} JPEGs, {len(assets)} assets", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ausgeoid2020", type=Path, required=True, help="PROJ AUSGeoid2020 datum grid")
    parser.add_argument("--center", type=float, nargs=2, default=[-26.53555, 153.09530], metavar=("LAT", "LON"))
    parser.add_argument("--bounds", type=float, nargs=4, default=[-125., -125., 125., 125.],
                        metavar=("X0", "Z0", "X1", "Z1"))
    parser.add_argument("--max-depth", type=int, default=6, choices=range(1, 19),
                        help="coarser overview by default, increase for a small detailed crop")
    parser.add_argument("--max-tiles", type=int, default=384)
    parser.add_argument("--asset-span", type=float, default=64., help="group source tiles into separate native assets")
    parser.add_argument("--voxel-cell-m", type=float, default=.5)
    parser.add_argument("--visual-subdivision", type=int, default=2, choices=(1, 2, 4))
    parser.add_argument("--output", type=Path)
    parser.add_argument("--inspect", action="store_true")
    args = parser.parse_args()
    if not args.inspect and not args.output:
        parser.error("--output is required unless --inspect is used")
    x0, z0, x1, z1 = args.bounds
    if not (all(math.isfinite(value) for value in [*args.center, *args.bounds])
            and -31. <= args.center[0] <= -23. and 150. <= args.center[1] <= 156.
            and 0 < x1 - x0 <= 500 and 0 < z1 - z0 <= 500
            and .25 <= args.voxel_cell_m <= 10 and 24 <= args.asset_span <= 500
            and math.ceil((x1 - x0) / args.asset_span) * math.ceil((z1 - z0) / args.asset_span) <= 64
            and 1 <= args.max_tiles <= 1024):
        parser.error("invalid Coolum sample extent, tile budget or voxel dimensions")
    try:
        build(args)
    except (OSError, ValueError, KeyError, IndexError) as error:
        parser.exit(1, f"Coolum sample: {error}\n")


if __name__ == "__main__":
    main()
