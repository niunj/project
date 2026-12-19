#!/usr/bin/env python3
"""Read a bounded I3S IntegratedMesh view into a local textured OBJ.

The output is an evaluation reference and uses east, up, south metres.
Dependencies: numpy, pyproj and Pillow.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import gzip
import hashlib
import io
import itertools
import json
import math
from pathlib import Path
import re
import shutil
import struct
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, Request, build_opener

import numpy as np
from PIL import Image
from pyproj import Transformer


DEFAULT_SERVICE = (
    "https://www.historygis.udd.gov.taipei/arcgis/rest/services/Hosted/"
    "mesh_202503/SceneServer/layers/0"
)
SUPPORTED_HOSTS = {"www.historygis.udd.gov.taipei", "historygis.udd.gov.taipei"}
MAX_INDEX = 8192
MAX_NODE_PAGES = 64
MAX_GEOMETRY = 32 * 1024 * 1024
MAX_JPEG = 16 * 1024 * 1024
METADATA_LIMIT = 1024 * 1024
SUPPORTED_SRID = (4326, 5773)


def service_url(value):
    uri = urlsplit(value.rstrip("/"))
    if (
        uri.scheme != "https"
        or uri.netloc not in SUPPORTED_HOSTS
        or uri.query
        or uri.fragment
        or not re.fullmatch(
            r"/arcgis/rest/services/Hosted/[A-Za-z0-9_-]+/SceneServer/layers/[0-9]+",
            uri.path,
        )
    ):
        raise ValueError("choose an HTTPS single-layer endpoint on the official Taipei history GIS")
    return uri.geturl()


class RejectRedirect(HTTPRedirectHandler):
    def redirect_request(self, request, stream, code, message, headers, url):
        raise ValueError(f"unexpected redirect from I3S HTTP endpoint: {code}")


def fetch(url, limit):
    request = Request(url, headers={"User-Agent": "VoxelEarth-I3S-reference/1"})
    for attempt in range(3):
        try:
            with build_opener(RejectRedirect()).open(request, timeout=20) as response:
                length = response.headers.get("Content-Length")
                if length is not None and int(length) > limit:
                    raise ValueError(f"declared resource exceeds {limit} bytes: {url}")
                source = response.read(limit + 1)
                content_encoding = response.headers.get("Content-Encoding")
            break
        except (TimeoutError, URLError) as error:
            if attempt == 2 or (isinstance(error, HTTPError) and error.code not in (429, 500, 502, 503, 504)):
                raise OSError(f"I3S request failed for {url}: {error}") from error
            time.sleep(.4 * (attempt + 1))
    if len(source) > limit:
        raise ValueError(f"resource exceeds {limit} bytes: {url}")
    if source.startswith(b"\x1f\x8b") or content_encoding == "gzip":
        with gzip.GzipFile(fileobj=io.BytesIO(source)) as decoded:
            source = decoded.read(limit + 1)
        if len(source) > limit:
            raise ValueError(f"uncompressed resource exceeds {limit} bytes: {url}")
    return source


def fetch_json(url):
    result = json.loads(fetch(url + "?f=json", METADATA_LIMIT))
    if not isinstance(result, dict) or "error" in result:
        raise ValueError(f"invalid I3S metadata: {url}")
    return result


def axes(lon, lat):
    lon, lat = np.radians([lon, lat])
    slon, clon, slat, clat = np.sin(lon), np.cos(lon), np.sin(lat), np.cos(lat)
    return np.array([[-slon, clon, 0], [clat * clon, clat * slon, slat],
                     [slat * clon, slat * slon, -clat]])


class Chart:
    def __init__(self, anchor, grid):
        self.frame = axes(anchor[1], anchor[0])
        self.ecef = Transformer.from_crs(4979, 4978, always_xy=True)
        self.origin = np.array(self.ecef.transform(anchor[1], anchor[0], anchor[2]))
        self.egm96 = Transformer.from_pipeline(
            "+proj=pipeline +step +proj=unitconvert +xy_in=deg +xy_out=rad "
            f'+step +proj=vgridshift +grids="{grid}" +multiplier=1 '
            "+step +proj=cart +ellps=WGS84"
        )

    def source_to_ecef(self, source):
        result = np.array(self.egm96.transform(*source.T, errcheck=True)).T
        if not np.isfinite(result).all():
            raise ValueError("EGM96 conversion returned a non-finite point")
        return result

    def local(self, ecef):
        return (ecef - self.origin) @ self.frame.T


CORNERS = np.array(list(itertools.product((-1, 1), repeat=3)))


def overlaps(node, chart, area):
    obb = node["obb"]
    center = np.asarray(obb["center"], dtype=np.float64)
    half = np.asarray(obb["halfSize"], dtype=np.float64)
    rotation = np.asarray(obb["quaternion"], dtype=np.float64)
    if center.shape != (3,) or half.shape != (3,) or rotation.shape != (4,):
        raise ValueError("malformed I3S oriented bound")
    if not np.isfinite(np.r_[center, half, rotation]).all() or np.any(half < 0):
        raise ValueError("invalid I3S oriented bound")
    length = np.linalg.norm(rotation)
    if not 0.9 < length < 1.1:
        raise ValueError("invalid I3S bound orientation")
    xyz, w = rotation[:3] / length, rotation[3] / length
    unrotated = CORNERS * half
    twice = 2 * np.cross(xyz, unrotated)
    rotated = unrotated + w * twice + np.cross(xyz, twice)
    point = chart.local(chart.source_to_ecef(center) + rotated)[:, [0, 2]]
    # North-up local conversion is stable within the clip; the margin avoids
    # false rejection from interpolation and source bound quantization.
    return np.all(point.max(axis=0) + 1 >= area[:2]) and np.all(point.min(axis=0) - 1 <= area[2:])


class Index:
    def __init__(self, url, page_size):
        self.url = url
        self.page_size = page_size
        self.pages = {}

    def node(self, number):
        if not isinstance(number, int) or not 0 <= number < MAX_INDEX:
            raise ValueError("I3S child index is out of range")
        page, row = divmod(number, self.page_size)
        nodes = self.pages[page]
        if row >= len(nodes) or nodes[row]["index"] != number:
            raise ValueError(f"I3S node index {number} missing from page {page}")
        return nodes[row]

    def select(self, chart, area, limit, max_depth):
        pending = [0]
        depth = 0
        seen = set()
        selected = []
        with ThreadPoolExecutor(max_workers=4) as workers:
            while pending:
                if any(not isinstance(number, int) or not 0 <= number < MAX_INDEX for number in pending):
                    raise ValueError("I3S child index is out of range")
                pages = sorted({number // self.page_size for number in pending} - self.pages.keys())
                if len(self.pages) + len(pages) > MAX_NODE_PAGES or depth > 24:
                    raise ValueError("I3S hierarchy exceeded the sample index budget")
                for page, node_page in zip(pages, workers.map(
                    fetch_json, (f"{self.url}/nodepages/{page}" for page in pages)
                )):
                    self.pages[page] = node_page["nodes"]
                children_at_next_level = []
                for number in pending:
                    if number in seen:
                        raise ValueError("I3S node hierarchy repeats a node")
                    seen.add(number)
                    node = self.node(number)
                    if not overlaps(node, chart, area):
                        continue
                    children = node.get("children", [])
                    if children and (depth < max_depth or not node.get("mesh")):
                        children_at_next_level.extend(children)
                    elif node.get("mesh"):
                        if len(selected) >= limit:
                            raise ValueError("sample tile limit reached; choose a smaller AOI or lower detail")
                        selected.append(node)
                pending = children_at_next_level
                depth += 1
        return selected


def validate_layer(metadata):
    source = metadata["spatialReference"]
    if (source.get("wkid"), source.get("vcsWkid")) != SUPPORTED_SRID:
        raise ValueError("this importer requires WGS84 with EGM96 orthometric height")
    if metadata["layerType"] != "IntegratedMesh" or metadata["store"]["version"] != "1.8":
        raise ValueError("this importer requires an I3S 1.8 IntegratedMesh")
    if metadata["store"]["normalReferenceFrame"] != "east-north-up":
        raise ValueError("unsupported I3S normal reference frame")
    expected = [
        ("position", "Float32", 3), ("normal", "Float32", 3),
        ("uv0", "Float32", 2), ("color", "UInt8", 4),
        ("featureId", "UInt64", 1), ("faceRange", "UInt32", 2),
    ]
    for definition in metadata["geometryDefinitions"]:
        raw = definition["geometryBuffers"][0]
        if raw.get("offset") != 8 or any(
            (raw.get(name, {}).get("type"), raw.get(name, {}).get("component")) != (dtype, count)
            for name, dtype, count in expected
        ) or set(raw) != {"offset", *(name for name, _, _ in expected)}:
            raise ValueError("unsupported uncompressed I3S geometry layout")
    pages = metadata["nodePages"]["nodesPerPage"]
    if not isinstance(pages, int) or not 1 <= pages <= 128:
        raise ValueError("unsupported I3S page size")
    return pages


def read_tile(url, node, metadata, chart):
    mesh = node["mesh"]
    geometry, material = mesh["geometry"], mesh["material"]
    material_info = metadata["materialDefinitions"][material["definition"]]
    texture_set = material_info["pbrMetallicRoughness"]["baseColorTexture"]["textureSetDefinitionId"]
    formats = metadata["textureSetDefinitions"][texture_set]["formats"]
    texture_names = [item["name"] for item in formats if item["format"] == "jpg"]
    if len(texture_names) != 1 or not re.fullmatch(r"[0-9_]+", texture_names[0]):
        raise ValueError("I3S base color texture has no supported JPEG")
    if any(not isinstance(item["resource"], int) or not 0 <= item["resource"] < MAX_INDEX for item in (geometry, material)):
        raise ValueError("I3S resource identifier out of range")
    binary = fetch(f"{url}/nodes/{geometry['resource']}/geometries/0", MAX_GEOMETRY)
    if len(binary) < 8:
        raise ValueError("invalid I3S geometry header")
    vertices, features = struct.unpack_from("<II", binary)
    if (
        vertices != geometry["vertexCount"]
        or features != geometry["featureCount"]
        or vertices % 3
        or len(binary) != 8 + 36 * vertices + 16 * features
    ):
        raise ValueError("uncompressed I3S payload does not match its geometry definition")
    position = np.frombuffer(binary, dtype="<f4", count=vertices * 3, offset=8).reshape((-1, 3)).astype(np.float64)
    normals = np.frombuffer(binary, dtype="<f4", count=vertices * 3, offset=8 + 12 * vertices).reshape((-1, 3))
    uv = np.frombuffer(binary, dtype="<f4", count=vertices * 2, offset=8 + 24 * vertices).reshape((-1, 2)).copy()
    if not all(np.isfinite(values).all() for values in (position, normals, uv)):
        raise ValueError("non-finite vertex data in I3S geometry")
    center = np.array(node["obb"]["center"])
    position = chart.local(chart.source_to_ecef(position + center))
    east, up, south = axes(*center[:2])
    normals = normals @ np.array([east, -south, up]) @ chart.frame.T
    uv[:, 1] = 1.0 - uv[:, 1]  # I3S image coordinates to OBJ's lower-left origin.
    vertices_with_attributes = np.column_stack((position, normals, uv)).reshape((-1, 3, 8))
    image = fetch(f"{url}/nodes/{material['resource']}/textures/{texture_names[0]}", MAX_JPEG)
    with Image.open(io.BytesIO(image)) as picture:
        if picture.format != "JPEG" or max(picture.size) > 8192:
            raise ValueError("invalid I3S JPEG texture")
        picture.verify()
    return vertices_with_attributes, image, len(binary)


def clip_edge(poly, axis, boundary, direction):
    result = []
    for left, right in zip(np.roll(poly, 1, axis=0), poly):
        inside_left = direction * (left[axis] - boundary) >= 0
        inside_right = direction * (right[axis] - boundary) >= 0
        if inside_left != inside_right:
            crossing = left + ((boundary - left[axis]) / (right[axis] - left[axis])) * (right - left)
            crossing[axis] = boundary
            result.append(crossing)
        if inside_right:
            result.append(right)
    return np.asarray(result)


def clip(triangles, area):
    position = triangles[:, :, [0, 2]]
    low, high = position.min(axis=1), position.max(axis=1)
    intersects = np.all(high >= area[:2], axis=1) & np.all(low <= area[2:], axis=1)
    inside = np.all(low >= area[:2], axis=1) & np.all(high <= area[2:], axis=1)
    edge_triangles = []
    for polygon in triangles[intersects & ~inside]:
        for axis, edge, direction in ((0, 0, 1), (2, 1, 1), (0, 2, -1), (2, 3, -1)):
            polygon = clip_edge(polygon, axis, area[edge], direction)
            if len(polygon) < 3:
                break
        for index in range(1, len(polygon) - 1):
            edge_triangles.append(polygon[[0, index, index + 1]])
    result = triangles[inside]
    if edge_triangles:
        result = np.concatenate((result, edge_triangles))
    edges = result[:, 1:, :3] - result[:, :1, :3]
    return result[np.linalg.norm(np.cross(edges[:, 0], edges[:, 1]), axis=1) > 1.e-9]


def tile_coverage(triangles, mask, area):
    position = triangles[:, :, [0, 2]]
    steps = mask.shape[0]
    origin, span = area[:2], area[2:] - area[:2]
    raster = (position - origin) * (steps / span)
    for triangle in raster:
        low = np.maximum(0, np.ceil(triangle.min(axis=0) - .5).astype(int))
        high = np.minimum(steps - 1, np.floor(triangle.max(axis=0) - .5).astype(int))
        if np.any(low > high):
            continue
        xx, yy = np.ogrid[low[0] : high[0] + 1, low[1] : high[1] + 1]
        edge_values = [
            (b[0] - a[0]) * (yy + .5 - a[1]) - (b[1] - a[1]) * (xx + .5 - a[0])
            for a, b in zip(np.roll(triangle, 1, axis=0), triangle)
        ]
        mask[low[0] : high[0] + 1, low[1] : high[1] + 1] |= (
            np.all(np.asarray(edge_values) >= -1.e-7, axis=0) |
            np.all(np.asarray(edge_values) <= 1.e-7, axis=0)
        )


def write_tile(obj, mtl, texture_folder, node, start, triangles, texture):
    name = f"tile_{node}"
    texture_path = texture_folder / f"{name}.jpg"
    texture_path.write_bytes(texture)
    mtl.write(f"newmtl {name}\nKd 1 1 1\nd 1\nillum 1\nmap_Kd textures/{texture_path.name}\n\n")
    vertices = triangles.reshape((-1, 8))
    normals = vertices[:, 3:6]
    lengths = np.linalg.norm(normals, axis=1, keepdims=True)
    normals = np.where(lengths > 1.e-8, normals / np.maximum(lengths, 1.e-8), [0., 1., 0.])
    obj.write(f"o {name}\nusemtl {name}\n")
    np.savetxt(obj, vertices[:, :3], fmt="v %.6f %.6f %.6f")
    np.savetxt(obj, vertices[:, 6:], fmt="vt %.7f %.7f")
    np.savetxt(obj, normals, fmt="vn %.7f %.7f %.7f")
    for index in range(start, start + len(vertices), 3):
        obj.write(f"f {index}/{index}/{index} {index+1}/{index+1}/{index+1} {index+2}/{index+2}/{index+2}\n")
    return len(vertices)


def build(args):
    chart = Chart(args.anchor, args.egm96.resolve(strict=True))
    area = np.asarray(args.bounds)
    if not np.isfinite(area).all() or np.any(area[:2] >= area[2:]) or np.any(area[2:] - area[:2] > 500):
        raise ValueError("sample bounds must specify a positive local XZ rectangle no larger than 500 × 500 m")
    metadata = fetch_json(args.service)
    index = Index(args.service, validate_layer(metadata))
    selected = index.select(chart, area, args.max_tiles, args.max_depth)
    if not selected:
        raise ValueError("I3S source does not intersect the local sample area")
    print(f"Selected {len(selected)} I3S nodes from {len(index.pages)} node pages", flush=True)
    if args.inspect:
        print(json.dumps({"source_revision": metadata["version"], "nodes": [node["index"] for node in selected],
                          "source_triangles": sum(node["mesh"]["geometry"]["vertexCount"] // 3 for node in selected)}))
        return
    target = args.output.resolve()
    if target.exists():
        raise ValueError(f"choose an empty evaluation output path: {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=".i3s-reference-", dir=target.parent))
    try:
        tile_hashes = []
        count = 0
        low, high = np.full(3, np.inf), np.full(3, -np.inf)
        mask = np.zeros((125, 125), dtype=bool)
        textures = staging / "textures"
        textures.mkdir()
        with (staging / "reality.obj").open("w") as obj, (staging / "reality.mtl").open("w") as mtl:
            obj.write("# Photogrammetry from Taipei Department of Urban Development\nmtllib reality.mtl\n")
            with ThreadPoolExecutor(max_workers=3) as pool:
                for base in range(0, len(selected), 3):
                    group = selected[base : base + 3]
                    jobs = [pool.submit(read_tile, args.service, node, metadata, chart) for node in group]
                    for node, job in zip(group, jobs):
                        geometry, texture, decoded_bytes = job.result()
                        visible = clip(geometry, area)
                        if not len(visible):
                            continue
                        tile_coverage(visible, mask, area)
                        low = np.minimum(low, visible[:, :, :3].min(axis=(0, 1)))
                        high = np.maximum(high, visible[:, :, :3].max(axis=(0, 1)))
                        count += write_tile(obj, mtl, textures, node["index"], count + 1, visible, texture)
                        tile_hashes.append({"node": node["index"], "source_triangles": len(geometry),
                                            "clipped_triangles": len(visible), "geometry_bytes": decoded_bytes,
                                            "jpeg_bytes": len(texture), "jpeg_sha256": hashlib.sha256(texture).hexdigest()})
        if not count:
            raise ValueError("I3S candidate bounds touch the sample but contain no faces inside it")
        result = {
            "format": "vsgraysim-oblique-patch-v1",
            "source_attribution": "Taipei City Government Department of Urban Development",
            "source_id": f'{args.service}@{metadata["version"]}',
            "source_url": args.service, "source_revision": metadata["version"],
            "source_update": metadata.get("serviceUpdateTimeStamp"),
            "role": "visual_reference",
            "assets": [{"id": "reality-i3s", "path": "reality.obj", "voxel_cell_m": args.voxel_cell_m}],
            "anchor": [*args.anchor, 0.0], "bounds_xz_m": args.bounds,
            "source_horizontal_epsg": 4326, "source_vertical_epsg": 5773,
            "egm96_sha256": hashlib.sha256(args.egm96.read_bytes()).hexdigest(),
            "triangles": count // 3, "textures": len(tile_hashes),
            "geometry_bounds_m": [low.tolist(), high.tolist()],
            "coverage_ratio_xz": float(mask.mean()), "coverage_sampling": "125 x 125 sample centers",
            "selected_node_count": len(selected), "node_page_count": len(index.pages), "tiles": tile_hashes,
        }
        (staging / "sample.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n")
        staging.rename(target)
        print(f"{target}: {count // 3:,} faces and {len(tile_hashes)} textures, {mask.mean():.1%} XZ coverage", flush=True)
    except BaseException:
        shutil.rmtree(staging)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--service", type=service_url, default=DEFAULT_SERVICE)
    parser.add_argument("--anchor", type=float, nargs=3, default=[25.0558, 121.6138, 0.],
                        metavar=("LAT", "LON", "ELLIPSOID_M"))
    parser.add_argument("--bounds", type=float, nargs=4, default=[0, -250, 250, 0],
                        metavar=("X0", "Z0", "X1", "Z1"))
    parser.add_argument("--egm96", type=Path, required=True, help="PROJ datum grid us_nga_egm96_15.tif")
    parser.add_argument("--max-tiles", type=int, choices=range(1, 65), default=24)
    parser.add_argument("--max-depth", type=int, choices=range(1, 13), default=5)
    parser.add_argument("--voxel-cell-m", type=float, default=1.5, help="cell size in the downstream comparison")
    parser.add_argument("--inspect", action="store_true", help="resolve the AOI using I3S metadata only")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if not args.inspect and not args.output:
        parser.error("--output is required unless --inspect is set")
    if any(not math.isfinite(value) for value in args.anchor) or abs(args.anchor[0]) > 89 or abs(args.anchor[1]) > 180:
        parser.error("invalid geographic anchor")
    if not 0 < args.voxel_cell_m <= 10:
        parser.error("--voxel-cell-m must be in (0, 10]")
    try:
        build(args)
    except (OSError, URLError, KeyError, ValueError) as error:
        parser.exit(1, f"I3S sample: {error}\n")


if __name__ == "__main__":
    main()
