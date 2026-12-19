#!/usr/bin/env python3
"""Build a visual Coolum mosaic from coarse and leaf-level I3S assets."""
from argparse import ArgumentParser
from array import array
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory

import numpy as np

from prepare_nangang_i3s import clip

BOUNDARY_EPSILON = 2.0e-6


def read_manifest(path):
    info = json.loads(path.read_text(encoding="utf-8"))
    if info.get("format") != "vsgraysim-oblique-patch-v1":
        raise ValueError(f"unsupported source manifest: {path}")
    bounds = np.asarray(info["bounds_xz_m"], dtype=float)
    if bounds.shape != (4,) or not np.isfinite(bounds).all() or np.any(bounds[:2] >= bounds[2:]):
        raise ValueError(f"invalid footprint: {path}")
    for asset in info["assets"]:
        if "/" in asset["id"] or "\\" in asset["id"] or asset["id"] in ("", ".", ".."):
            raise ValueError(f"invalid asset ID: {asset['id']}")
    return info, bounds


def outside_rectangles(outer, inner):
    x0, z0, x1, z1 = outer
    opening_x0, opening_z0, opening_x1, opening_z1 = inner
    return [
        np.asarray(rect)
        for rect in (
            (x0, z0, opening_x0, z1),
            (opening_x1, z0, x1, z1),
            (opening_x0, z0, opening_x1, opening_z0),
            (opening_x0, opening_z1, opening_x1, z1),
        )
        if rect[0] < rect[2] and rect[1] < rect[3]
    ]


def read_grouped_obj(path):
    vertices, normals, uv = [], [], []
    groups = defaultdict(lambda: array("i"))
    material, mtl = None, None
    with path.open("rb") as source:
        for line in source:
            keyword, _, data = line.strip().partition(b" ")
            if keyword == b"v":
                vertices.append(tuple(map(float, data.split())))
            elif keyword == b"vn":
                normals.append(tuple(map(float, data.split())))
            elif keyword == b"vt":
                uv.append(tuple(map(float, data.split())))
            elif keyword == b"mtllib":
                if mtl is not None:
                    raise ValueError(f"multiple materials libraries: {path}")
                mtl = path.parent / data.decode("utf-8")
            elif keyword == b"usemtl":
                material = data.decode("utf-8")
            elif keyword == b"f":
                references = [tuple(map(int, token.split(b"/"))) for token in data.split()]
                if material is None or len(references) != 3 or any(
                    len(ref) != 3 or min(ref) < 1 for ref in references
                ):
                    raise ValueError(f"expected generated textured triangular OBJ: {path}")
                groups[material].extend(index - 1 for ref in references for index in ref)
    if not mtl or not groups:
        raise ValueError(f"missing generated geometry or materials: {path}")
    vertices = np.asarray(vertices)
    normals = np.asarray(normals)
    uv = np.asarray(uv)
    triangles = {}
    for name, references in groups.items():
        indices = np.frombuffer(references, dtype=np.int32).reshape((-1, 3, 3))
        triangles[name] = np.concatenate(
            (vertices[indices[:, :, 0]], normals[indices[:, :, 2]], uv[indices[:, :, 1]]), axis=2
        )
    return triangles, mtl


def materials_at(mtl, selected, destination):
    active = False
    result = []
    copied = set()
    for line in mtl.read_text(encoding="utf-8").splitlines():
        directive, _, parameter = line.strip().partition(" ")
        if directive == "newmtl":
            active = parameter in selected
        if active:
            result.append(line)
            if directive == "map_Kd":
                path = Path(parameter)
                if path.is_absolute() or ".." in path.parts:
                    raise ValueError(f"non-local texture in {mtl}")
                if path in copied:
                    continue
                copied.add(path)
                output = destination / path
                output.parent.mkdir(parents=True, exist_ok=True)
                try:
                    os.link(mtl.parent / path, output)
                except OSError:
                    shutil.copy2(mtl.parent / path, output)
    (destination / "reality.mtl").write_text("\n".join(result) + "\n", encoding="utf-8")


def exclude_inner(groups, outside):
    clipped = {}
    for name, triangles in groups.items():
        pieces = [clip(triangles, rect) for rect in outside]
        nonempty = [part for part in pieces if len(part)]
        if nonempty:
            clipped[name] = np.concatenate(nonempty)
    return clipped


class DetailEdge:
    """Piecewise-linear trace of the detail tile's upward-facing surface."""

    def __init__(self, geometry, axis, coordinate, low, high):
        self.axis = axis
        self.coordinate = coordinate
        self.along = 2 - axis
        self.low, self.high = low, high
        positions = geometry[:, :, :3]
        boundary = np.abs(positions[:, :, axis] - coordinate) <= BOUNDARY_EPSILON
        faces = positions[boundary.sum(axis=1) >= 2]
        boundary = boundary[boundary.sum(axis=1) >= 2]
        normal = np.cross(faces[:, 1] - faces[:, 0], faces[:, 2] - faces[:, 0])
        up = normal[:, 1] > .55 * np.linalg.norm(normal, axis=1)
        segments = []
        for first, last in ((0, 1), (1, 2), (2, 0)):
            points = faces[up & boundary[:, first] & boundary[:, last]][:, [first, last], :]
            segment = points[:, :, [self.along, 1]]
            order = np.argsort(segment[:, :, 0], axis=1)
            segment = np.take_along_axis(segment, order[:, :, None], axis=1)
            segments.append(segment[segment[:, 1, 0] - segment[:, 0, 0] > BOUNDARY_EPSILON])
        self.segments = np.concatenate(segments)

    def contains(self, points):
        along = points[..., self.along]
        return ((np.abs(points[..., self.axis] - self.coordinate) <= BOUNDARY_EPSILON)
                & (along >= self.low - BOUNDARY_EPSILON)
                & (along <= self.high + BOUNDARY_EPSILON))

    def height(self, along, expected, tolerance):
        start, stop = self.segments[:, 0], self.segments[:, 1]
        hits = (start[:, 0] <= along + BOUNDARY_EPSILON) & (stop[:, 0] >= along - BOUNDARY_EPSILON)
        start, stop = start[hits], stop[hits]
        if not len(start):
            return None
        weight = np.clip((along - start[:, 0]) / (stop[:, 0] - start[:, 0]), 0., 1.)
        heights = start[:, 1] + weight * (stop[:, 1] - start[:, 1])
        height = heights[np.argmin(np.abs(heights - expected))]
        return height if abs(height - expected) <= tolerance else None

    def breaks(self, first, last, tolerance):
        start, stop = first[self.along], last[self.along]
        if abs(stop - start) <= BOUNDARY_EPSILON:
            return []
        lower, upper = sorted((start, stop))
        ends = self.segments.reshape((-1, 2))
        ends = ends[(ends[:, 0] > lower + BOUNDARY_EPSILON) & (ends[:, 0] < upper - BOUNDARY_EPSILON)]
        weight = (ends[:, 0] - start) / (stop - start)
        near = np.abs(ends[:, 1] - (first[1] + weight * (last[1] - first[1]))) <= tolerance
        # Preserve the original edge's winding and UV interpolation at every knot.
        return np.unique(np.round(weight[near], 9))


def stitch_boundary(triangles, edges, tolerance, stats):
    touched = np.stack([edge.contains(triangles) for edge in edges])
    candidates = np.nonzero(touched.any(axis=(0, 2)))[0]
    out = [triangles[~touched.any(axis=(0, 2))]]

    def snap(point, profiles):
        heights = [edge.height(point[edge.along], point[1], tolerance) for edge in profiles]
        heights = [height for height in heights if height is not None]
        if heights:
            height = min(heights, key=lambda value: abs(value - point[1]))
            distance = abs(height - point[1])
            stats["matched_vertices"] += 1
            stats["max_correction_m"] = max(stats["max_correction_m"], float(distance))
            point[1] = height
        else:
            stats["unmatched_vertices"] += 1

    for index in candidates:
        triangle = triangles[index]
        moved = triangle.copy()
        membership = touched[:, index]
        for vertex in range(3):
            if membership[:, vertex].any():
                snap(moved[vertex], [edge for edge, hit in zip(edges, membership[:, vertex]) if hit])
        split = False
        for first, last, opposite in ((0, 1, 2), (1, 2, 0), (2, 0, 1)):
            profiles = np.nonzero(membership[:, first] & membership[:, last] & ~membership[:, opposite])[0]
            if not len(profiles):
                continue
            edge = edges[profiles[0]]
            knots = edge.breaks(triangle[first], triangle[last], tolerance)
            if not len(knots):
                continue
            points = [moved[first]]
            for weight in knots:
                point = triangle[first] + weight * (triangle[last] - triangle[first])
                snap(point, [edge])
                points.append(point)
            points.append(moved[last])
            out.append(np.array([[a, b, moved[opposite]] for a, b in zip(points, points[1:])]))
            stats["inserted_knots"] += len(knots)
            split = True
            break
        if not split:
            out.append(moved[None])
    return np.concatenate(out)


def write_obj(directory, source, mtl, groups, credit):
    directory.mkdir()
    materials_at(mtl, groups, directory)
    with (directory / "reality.obj").open("w", encoding="utf-8") as output:
        output.write(f"# {credit}\n# Detail footprint clipped from {source.name}.\nmtllib reality.mtl\n")
        first = 1
        for name, triangles in groups.items():
            raw = triangles.reshape((-1, 8))
            normals = raw[:, 3:6]
            lengths = np.linalg.norm(normals, axis=1, keepdims=True)
            normals = np.where(lengths > 1.e-9, normals / np.maximum(lengths, 1.e-9), [0., 1., 0.])
            output.write(f"o {name}\nusemtl {name}\n")
            np.savetxt(output, raw[:, 0:3], fmt="v %.7f %.7f %.7f")
            np.savetxt(output, raw[:, 6:8], fmt="vt %.8f %.8f")
            np.savetxt(output, normals, fmt="vn %.8f %.8f %.8f")
            for index in range(first, first + len(raw), 3):
                output.write(f"f {index}/{index}/{index} {index+1}/{index+1}/{index+1} {index+2}/{index+2}/{index+2}\n")
            first += len(raw)


def merge(overview_path, detail_path, out, tolerance, detail_subdivision):
    overview, bounds = read_manifest(overview_path)
    detail, opening = read_manifest(detail_path)
    revision_fields = ("anchor", "source_id", "source_url", "source_revision", "source_vertical_epsg")
    if any(overview.get(name) != detail.get(name) for name in revision_fields):
        raise ValueError("overview and detail do not share a source revision and geodetic chart")
    if np.any(opening[:2] < bounds[:2]) or np.any(opening[2:] > bounds[2:]) or np.array_equal(bounds, opening):
        raise ValueError("detail footprint must be a proper subset of the overview")
    outside = outside_rectangles(bounds, opening)
    x0, z0, x1, z1 = opening
    edges = []
    if tolerance > 0.:
        detail_triangles = np.concatenate([
            triangles
            for asset in detail["assets"]
            for triangles in read_grouped_obj(detail_path.parent / asset["path"])[0].values()
        ])
        edges = [DetailEdge(detail_triangles, *args) for args in (
            (0, x0, z0, z1), (0, x1, z0, z1), (2, z0, x0, x1), (2, z1, x0, x1),
        )]
        del detail_triangles
    seam = {"matched_vertices": 0, "unmatched_vertices": 0, "inserted_knots": 0,
            "max_correction_m": 0., "correction_limit_m": tolerance}
    assets = []
    counts = {"overview_faces": 0, "retained_overview_faces": 0, "detail_faces": detail["triangles"]}
    credit = overview["source_attribution"]
    if not isinstance(credit, str) or "\n" in credit:
        raise ValueError("source attribution must be one line")
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        raise ValueError(f"output already exists: {out}")
    with TemporaryDirectory(prefix=".hybrid-", dir=out.parent) as temporary:
        staging = Path(temporary) / "payload"
        staging.mkdir()
        for asset in overview["assets"]:
            source = (overview_path.parent / asset["path"]).resolve(strict=True)
            read, mtl = read_grouped_obj(source)
            face_count = sum(len(triangles) for triangles in read.values())
            counts["overview_faces"] += face_count
            mesh_bounds = np.concatenate([
                triangles[:, :, [0, 2]].reshape((-1, 2)) for triangles in read.values()
            ])
            low, high = mesh_bounds.min(axis=0), mesh_bounds.max(axis=0)
            if np.any(high < opening[:2] - BOUNDARY_EPSILON) or np.any(low > opening[2:] + BOUNDARY_EPSILON):
                rel = os.path.relpath(source, out)
            else:
                remaining = exclude_inner(read, outside)
                if not remaining:
                    continue
                if edges:
                    remaining = {name: stitch_boundary(triangles, edges, tolerance, seam)
                                 for name, triangles in remaining.items()}
                target = staging / f"overview-{asset['id']}"
                write_obj(target, source, mtl, remaining, credit)
                rel = f"{target.name}/reality.obj"
                face_count = sum(len(triangles) for triangles in remaining.values())
            counts["retained_overview_faces"] += face_count
            assets.append({**asset, "id": f"overview-{asset['id']}", "path": rel})
        for asset in detail["assets"]:
            source = (detail_path.parent / asset["path"]).resolve(strict=True)
            item = {**asset, "id": f"detail-{asset['id']}", "path": os.path.relpath(source, out)}
            if detail_subdivision is not None:
                item["visual_subdivision"] = detail_subdivision
            assets.append(item)
        if not 1 <= len(assets) <= 64 or len({asset["id"] for asset in assets}) != len(assets):
            raise ValueError("merged manifest violates the native tile count or unique IDs")
        info = {
            key: value for key, value in overview.items()
            if key not in ("assets", "triangles", "tiles", "textures", "environment_snapshot")
        }
        info.update(
            assets=assets, detail_bounds_xz_m=opening.tolist(), visual_only_seam=seam,
            triangles=counts["retained_overview_faces"] + counts["detail_faces"],
            source_tiers={
                "overview": {"manifest": os.path.relpath(overview_path, out),
                             "sha256": hashlib.sha256(overview_path.read_bytes()).hexdigest()},
                "detail": {"manifest": os.path.relpath(detail_path, out),
                           "sha256": hashlib.sha256(detail_path.read_bytes()).hexdigest()},
                "triangle_counts": counts,
            },
        )
        if "environment_snapshot" in overview:
            environment = (overview_path.parent / overview["environment_snapshot"]).resolve(strict=True)
            info["environment_snapshot"] = os.path.relpath(environment, out)
        (staging / "sample.json").write_text(json.dumps(info, indent=2, allow_nan=False) + "\n", encoding="utf-8")
        staging.rename(out)
    print(json.dumps({**counts, "retained_assets": len(assets), "visual_only_seam": seam,
                      "sample": str(out / "sample.json")}, indent=2))


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("overview", type=Path)
    parser.add_argument("detail", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--max-height-correction", type=float, default=.25)
    parser.add_argument("--detail-subdivision", choices=(1, 2, 4), type=int)
    args = parser.parse_args()
    if not 0. <= args.max_height_correction <= 1.:
        parser.error("max height correction must be within [0, 1] metres")
    merge(args.overview.resolve(strict=True), args.detail.resolve(strict=True), args.out.resolve(),
          args.max_height_correction, args.detail_subdivision)
