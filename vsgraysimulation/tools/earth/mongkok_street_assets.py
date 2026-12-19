#!/usr/bin/env python3
"""Cook a local East/Up/South road section and street furniture into visual glTF tiles."""

import argparse
from collections import defaultdict
from dataclasses import dataclass
import json
import math
import os
from pathlib import Path

import numpy as np
from PIL import Image


UP = np.array((0., 1., 0.))
ASPHALT = Path(__file__).resolve().parents[2] / "models/Environment/NangangRenderStudy/asphalt.jpg"


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")


class Mesh:
    def __init__(self):
        self.vertices = []
        self.indices = []

    def polygon(self, points, uv=None):
        points = np.asarray(points, dtype=float)
        if uv is None:
            uv = ([(0., 1.), (1., 1.), (1., 0.), (0., 0.)][:len(points)] if len(points) <= 4
                  else [(0., 0.)] * len(points))
        for index in range(1, len(points) - 1):
            triangle = points[[0, index, index + 1]]
            face = np.cross(triangle[1] - triangle[0], triangle[2] - triangle[0])
            magnitude = np.linalg.norm(face)
            if magnitude < 1.e-10:
                continue
            normal = face / magnitude
            self.indices.extend(range(len(self.vertices), len(self.vertices) + 3))
            self.vertices.extend((*point, *normal, *uv[corner])
                                 for point, corner in zip(triangle, (0, index, index + 1)))

    def quad(self, points, uv=None):
        self.polygon(points, uv)

    def box(self, center, right, front, dimensions):
        width, height, depth = np.asarray(dimensions) * .5
        x, y, z = right * width, UP * height, front * depth
        for u, v, offset in ((x, y, z), (-x, y, -z), (-z, y, x), (z, y, -x),
                             (x, -z, y), (x, z, -y)):
            origin = center + offset
            self.quad((origin - u - v, origin + u - v, origin + u + v, origin - u + v))

    def column(self, base, top, bottom_radius, top_radius, sides=12, caps=False):
        direction = top - base
        direction /= np.linalg.norm(direction)
        helper = np.array((0., 0., 1.)) if abs(direction[2]) < .8 else UP
        right = np.cross(direction, helper)
        right /= np.linalg.norm(right)
        front = np.cross(direction, right)
        radial = [math.cos(i*math.tau/sides)*right + math.sin(i*math.tau/sides)*front for i in range(sides)]
        for i, first in enumerate(radial):
            last = radial[(i+1) % sides]
            self.quad((base + bottom_radius*first, base + bottom_radius*last,
                       top + top_radius*last, top + top_radius*first))
        if caps:
            self.polygon([base + bottom_radius*axis for axis in reversed(radial)])
            self.polygon([top + top_radius*axis for axis in radial])


def write_gltf(path, collections, materials):
    """Write collections of local geometry and portable glTF PBR materials."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    blob = bytearray()
    views, accessors, primitives, material_table = [], [], [], []
    images, image_indices = [], {}

    def texture(file):
        uri = Path(os.path.relpath(Path(file), path.parent)).as_posix()
        if uri not in image_indices:
            image_indices[uri] = len(images)
            images.append({"uri": uri})
        return {"index": image_indices[uri]}

    for name, mesh in collections.items():
        if not mesh.indices:
            continue
        material = materials[name]
        pbr = {"baseColorTexture": texture(material["base"]),
               "metallicFactor": material.get("metallic", 0.),
               "roughnessFactor": material.get("roughness", 1.)}
        if "color" in material:
            pbr["baseColorFactor"] = material["color"]
        appearance = {"name": name, "pbrMetallicRoughness": pbr}
        if "normal" in material:
            appearance["normalTexture"] = texture(material["normal"])
        if "orm" in material:
            pbr["metallicRoughnessTexture"] = texture(material["orm"])
            appearance["occlusionTexture"] = texture(material["orm"])
        if "emissive" in material:
            appearance["emissiveFactor"] = material["emissive"]
        vertices = np.asarray(mesh.vertices, dtype="<f4")
        indices = np.asarray(mesh.indices, dtype="<u4")
        vertices_offset = len(blob)
        blob.extend(vertices.tobytes())
        indices_offset = len(blob)
        blob.extend(indices.tobytes())
        base_view = len(views)
        views.extend((
            {"buffer": 0, "byteOffset": vertices_offset, "byteLength": vertices.nbytes, "byteStride": 32, "target": 34962},
            {"buffer": 0, "byteOffset": indices_offset, "byteLength": indices.nbytes, "target": 34963},
        ))
        first = len(accessors)
        for offset, kind in ((0, "VEC3"), (12, "VEC3"), (24, "VEC2")):
            accessor = {"bufferView": base_view, "byteOffset": offset, "componentType": 5126,
                        "count": len(vertices), "type": kind}
            if offset == 0:
                accessor.update(min=vertices[:, :3].min(axis=0).tolist(), max=vertices[:, :3].max(axis=0).tolist())
            accessors.append(accessor)
        accessors.append({"bufferView": base_view + 1, "componentType": 5125, "count": len(indices), "type": "SCALAR"})
        primitives.append({"attributes": {"POSITION": first, "NORMAL": first + 1, "TEXCOORD_0": first + 2},
                           "indices": first + 3, "material": len(material_table), "mode": 4})
        material_table.append(appearance)
    if not primitives:
        raise ValueError(f"no triangles in {path}")
    binary = path.with_suffix(".bin")
    binary.write_bytes(blob)
    write_json(path, {"asset": {"version": "2.0", "generator": "Mong Kok street assets"},
                      "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
                      "meshes": [{"name": path.stem, "primitives": primitives}],
                      "materials": material_table, "textures": [{"source": i} for i in range(len(images))],
                      "images": images, "buffers": [{"byteLength": len(blob), "uri": binary.name}],
                      "bufferViews": views, "accessors": accessors})


@dataclass(frozen=True)
class Junction:
    station: float
    half_span: float
    left_length: float
    right_length: float


class Street:
    def __init__(self, plan):
        self.center = np.array(plan["center_xz_m"], dtype=float)
        self.along = np.array(plan["along_xz"], dtype=float)
        self.along /= np.linalg.norm(self.along)
        self.right = self.along[::-1] * (1., -1.)
        self.stations = np.array(plan["stations"], dtype=float)
        self.drive_half = float(plan["drive_half_m"])
        self.sidewalk = float(plan["sidewalk_m"])
        self.junctions = [Junction(float(row["station_m"]), float(row["half_span_m"]),
                                   float(row["left_length_m"]), float(row["right_length_m"]))
                          for row in plan["junctions"]]
        self.start, self.end = self.stations[[0, -1], 0]
        if not np.isfinite(self.stations).all() or np.any(np.diff(self.stations[:, 0]) <= 0.):
            raise ValueError("road stations and heights must be finite with increasing stations")
        if not np.isfinite(self.along).all() or not np.isfinite(self.center).all():
            raise ValueError("invalid street alignment")
        if not (2. < self.drive_half < 25. and 0.8 < self.sidewalk < 9.):
            raise ValueError("invalid road or sidewalk width")

    def xz(self, station, offset):
        return self.center + station*self.along + offset*self.right

    def coordinates(self, xz):
        delta = xz - self.center
        return float(delta @ self.along), float(delta @ self.right)

    def road_height(self, station, offset):
        crown = .065*min(1., abs(offset)/self.drive_half)
        return np.interp(station, self.stations[:, 0], self.stations[:, 1]) - crown

    def sidewalk_rise(self, station, offset, side_road):
        distance = (abs(abs(offset) - self.drive_half) if side_road else
                    min((abs(abs(station-j.station) - j.half_span) for j in self.junctions), default=100.))
        return .13*np.clip((distance-.2)/2.7, .18, 1.)

    def point(self, station, offset, sidewalk=False, side_road=False):
        x, z = self.xz(station, offset)
        y = self.road_height(station, offset)
        if sidewalk:
            y += self.sidewalk_rise(station, offset, side_road)
        return np.array((x, y, z))


def strips(low, high, breaks=(), max_length=2.):
    edges = sorted({float(low), float(high), *(float(k) for k in breaks if low < k < high)})
    count = (max(1, math.ceil((last - first)/max_length)) for first, last in zip(edges, edges[1:]))
    return np.concatenate([np.linspace(first, last, steps+1)[:-1]
                           for first, last, steps in zip(edges, edges[1:], count)] + [[high]])


def grid(mesh, street, window, atlas, sidewalk=False, side_road=False):
    s0, s1, k0, k1 = window
    a0, a1, b0, b1 = atlas
    stations = strips(s0, s1, street.stations[:, 0])
    offsets = strips(k0, k1, (-street.drive_half, 0., street.drive_half))
    for first_s, last_s in zip(stations, stations[1:]):
        for first_k, last_k in zip(offsets, offsets[1:]):
            corners = ((first_s, first_k), (last_s, first_k), (last_s, last_k), (first_s, last_k))
            points = [street.point(s, k, sidewalk, side_road) for s, k in corners]
            uv = [((k-b0)/(b1-b0), (s-a0)/(a1-a0)) for s,k in corners]
            mesh.quad(points, uv)


def curb(mesh, street, start, end, fixed, direction, side_road=False):
    axis = strips(start, end, street.stations[:, 0] if not side_road else ())
    for first, last in zip(axis, axis[1:]):
        a, b = ((fixed, first), (fixed, last)) if side_road else ((first, fixed), (last, fixed))
        face = [street.point(*a), street.point(*b),
                street.point(*b, sidewalk=True, side_road=side_road),
                street.point(*a, sidewalk=True, side_road=side_road)]
        reverse = direction > 0 if side_road else direction < 0
        mesh.quad(face[::-1] if reverse else face)


def _box_distance(value, a, b):
    return np.maximum(a - value, value - b)


def _modular_distance(value, period):
    return abs(np.remainder(value+period*.5, period) - period*.5)


def road_textures(folder, street, atlas, source, side_road=None):
    a, b, c, d = atlas
    width, height = [max(128, min(1152, math.ceil(length*36.))) for length in (d-c, b-a)]
    s, k = np.meshgrid(a + (np.arange(height, dtype=np.float32)+.5)*(b-a)/height,
                       c + (np.arange(width, dtype=np.float32)+.5)*(d-c)/width, indexing="ij")
    drive_up = ((abs(k) <= street.drive_half) if side_road is None else
                (abs(s-side_road.station) <= side_road.half_span))
    slow_variation = np.sin(s*.31+k*.16)*2. + np.cos(s*.79-k*.65)*1.5
    tex_s = s*.135 + .16*np.sin(k*.25) + .07*np.cos(s*.31)
    tex_k = k*.135 + .14*np.cos(s*.26) + .05*np.sin(k*.89)
    # Mirror the source at repeat boundaries and combine a smaller, shifted layer.
    def lookup(y, x):
        rows = np.abs(np.remainder(y, 2.)-1.)*(source.shape[0]-1)
        cols = np.abs(np.remainder(x, 2.)-1.)*(source.shape[1]-1)
        return source[rows.astype(int), cols.astype(int)]

    ground = lookup(tex_s, tex_k)*.60 + lookup(tex_s*1.57+.15, tex_k*1.42+.34)*.24
    ground = ground.mean(axis=2) + slow_variation - 6.
    if side_road:
        edge = side_road.half_span-abs(s-side_road.station)
        ink_axis, across = k, s-side_road.station
    else:
        edge = street.drive_half-abs(k)
        ink_axis, across = s, k
    tyre = np.exp(-np.square((_modular_distance(across+1.15, 3.35)-.71)/.44))
    ground -= 5.5*tyre
    concrete_joints = (np.minimum(_modular_distance(s + .175*(np.floor(k/.38) % 2.), .70),
                                  _modular_distance(k, .38)) < .0125)
    concrete = (122. + 8.*np.sin(np.floor((s+.39*np.floor(k/.37))/.72)*.81 +
                                np.floor(k/.38)*.55) + 3.3*slow_variation - concrete_joints*28.)
    just_curb = (abs(edge) < .155) & ~drive_up
    concrete = np.where(just_curb, 102. + slow_variation, concrete)
    concrete = np.where((~drive_up)&(edge < -.17)&(edge > -.28),concrete*.86,concrete)
    white = (_modular_distance(abs(across)+1.67, 3.35) < .057) & (np.remainder(ink_axis+1.6, 7.5) < 2.6)
    white |= abs(across) < .057
    yellow = (abs(edge-.25) < .053) | (abs(edge-.46) < .053)
    tactile = np.zeros_like(white)
    for junction in street.junctions:
        if side_road is None:
            section = abs(s - junction.station)
            in_intersection = section < junction.half_span
            approach_distance = section - junction.half_span
            box_border = (abs(section - (junction.half_span - .45)) < .072) | (abs(edge - .65) < .072)
            diagonal = (_modular_distance(s+k, 2.5) < .072) | (_modular_distance(s-k, 2.5) < .072)
            box = (section < junction.half_span-.36) & (edge > .55) & (box_border | diagonal)
            crossing = ((approach_distance > .65) & (approach_distance < 3.05) & (edge > .05))
            yellow &= approach_distance > 4.2
            yellow |= box | (crossing & (np.remainder(k+.28, 1.02) < .52))
            white &= approach_distance > 4.5
            white |= (abs(approach_distance-3.52) < .115) & (edge > .18) & (k*(s-junction.station) < 0.)
            tactile |= (~in_intersection & (approach_distance > .78) & (approach_distance < 2.96) &
                        (edge < -.23) & (edge > -1.01))
        elif side_road == junction:
            approach_distance = abs(k) - street.drive_half
            crossing = (approach_distance > 1.5) & (approach_distance < 3.9) & (edge > .16)
            yellow &= approach_distance > 4.8
            yellow |= crossing & (np.remainder(s+.42, 1.02) < .52)
            white &= approach_distance > 4.5
            white |= (abs(approach_distance-4.25) < .11) & (edge > .15) & ((s-junction.station)*k > 0.)
            tactile |= (approach_distance > 1.55) & (approach_distance < 3.78) & (edge < -.23) & (edge > -1.01)
    # Endpoints share the measured road height and receive less distinctive generated markings.
    fade = np.clip((np.minimum(s - street.start, street.end - s)-1.)/3., 0., 1.)
    paint_wear = np.clip((ground - 24.)*.012, .45, .95)*fade
    marking = np.where(yellow & drive_up, paint_wear, 0.)
    whitener = np.where(white & drive_up, paint_wear, 0.) * (1. - marking)

    concrete_color = concrete[..., None] + np.array((3., 1., -2.))
    detectable = np.where((_modular_distance(s, .17)<.054)&(_modular_distance(k, .17)<.054), 1.06, .84)
    concrete_color = np.where(tactile[...,None], np.array((161., 125., 53.))*detectable[...,None], concrete_color)
    color = np.where(drive_up[...,None], ground[...,None]+np.array((3., 1., 1.)), concrete_color)
    color = color*(1.-marking[...,None]) + np.array((218., 176., 49.))*marking[...,None]
    color = color*(1.-whitener[...,None]) + np.array((213., 215., 209.))*whitener[...,None]
    path_color, path_normal, path_orm = [folder / filename for filename in ("color.png", "normal.png", "orm.png")]
    Image.fromarray(np.uint8(np.clip(color, 0., 255.))).save(path_color)

    relief = np.where(drive_up, (ground-68.)*.00007,
                      concrete_joints*(-.0016) + (concrete-110.)*.00006 + tactile*detectable*.0012)
    derivative_s, derivative_k = np.gradient(relief, (b-a)/height, (d-c)/width)
    nz = 1./np.sqrt(1.+derivative_k*derivative_k+derivative_s*derivative_s)
    normal = np.stack((-derivative_k*nz, derivative_s*nz, nz), axis=2)
    Image.fromarray(np.uint8(np.clip(normal*127.5+127.5, 0., 255.))).save(path_normal)
    ao = np.where(drive_up, 1., np.where(concrete_joints, .86, .98))
    roughness = np.where(drive_up, np.clip(.85-.065*tyre+.004*slow_variation, .76, .96), .82)
    roughness = roughness*(1.-.13*np.maximum(marking, whitener))
    Image.fromarray(np.uint8(np.stack((ao, roughness, np.zeros_like(ao)), axis=2)*255.)).save(path_orm)
    return {"base": path_color, "normal": path_normal, "orm": path_orm, "metallic": 1.}


def pressure_cast(output, name, rgb, roughness, metallic=0., emissive=None):
    """Write a small constant-base material as an image for the native baker."""
    path = output / (name + ".png")
    Image.new("RGB", (8, 8), rgb).save(path)
    result = {"base": path, "roughness": roughness, "metallic": metallic}
    if emissive is not None:
        result["emissive"] = emissive
    return result


def main_surfaces(street):
    junction_edges = [j.station+sign*j.half_span for j in street.junctions for sign in (-1., 1.)]
    divisions = strips(street.start, street.end, junction_edges, max_length=32.)
    drive = street.drive_half
    extent = drive + street.sidewalk
    for index, (start, stop) in enumerate(zip(divisions, divisions[1:])):
        intersection = any(abs((start+stop)*.5-j.station) < j.half_span for j in street.junctions)
        if intersection:
            yield (f"mk-nathan-pavement-{index:02d}", (start, stop, -drive, drive),
                   [(start, stop, -drive, drive, False)], None)
        else:
            yield (f"mk-nathan-pavement-{index:02d}", (start, stop, -extent, extent),
                   [(start, stop, -drive, drive, False), (start, stop, -extent, -drive, True),
                    (start, stop, drive, extent, True)], None)


def side_surfaces(street):
    drive = street.drive_half
    extent = drive + street.sidewalk
    for index, junction in enumerate(street.junctions):
        start, stop = junction.station - junction.half_span, junction.station + junction.half_span
        for sign, length in ((-1., junction.left_length), (1., junction.right_length)):
            if length <= extent:
                continue
            low, high = sorted((sign*drive, sign*length))
            walk_low, walk_high = sorted((sign*extent, sign*length))
            direction = "west" if sign < 0. else "east"
            yield (f"mk-argyle-{index:02d}-{direction}", (start-street.sidewalk, stop+street.sidewalk, low, high),
                   [(start, stop, low, high, False), (start-street.sidewalk, start, walk_low, walk_high, True),
                    (stop, stop+street.sidewalk, walk_low, walk_high, True)], junction)


def furniture_materials(output):
    return {
        "painted-steel": pressure_cast(output, "painted-steel", (96, 107, 111), .42, .62),
        "black-polymer": pressure_cast(output, "black-polymer", (39, 42, 44), .73),
        "lens-off": pressure_cast(output, "lens-off", (42, 49, 45), .25),
        "red-signal": pressure_cast(output, "red-signal", (176, 25, 14), .26, emissive=[.70, .025, .01]),
        "green-signal": pressure_cast(output, "green-signal", (20, 149, 112), .26, emissive=[.012, .44, .26]),
        "matte-concrete": pressure_cast(output, "matte-concrete", (138, 134, 123), .81),
        "luminaire": pressure_cast(output, "luminaire", (207, 218, 212), .44),
    }


def fit_signal(meshes, street, location):
    station, offset = street.coordinates(np.array(location["xz_m"], dtype=float))
    ground = street.point(station, offset, sidewalk=True)
    angle = math.radians(float(location["heading_deg"]))
    front = np.array((math.sin(angle), 0., -math.cos(angle)))
    right = np.cross(UP, front)
    pylon = meshes["painted-steel"]
    pylon.column(ground - UP*.11, ground + UP*3.78, .082, .069, caps=True)
    pylon.column(ground - UP*.02, ground + UP*.20, .135, .10)
    arm = ground + UP*3.27 + right*.25
    pylon.column(ground + UP*3.27, arm, .036, .036, sides=8, caps=True)
    meshes["black-polymer"].box(arm, right, front, (.325, .92, .25))
    for i, delta in enumerate((.278, 0., -.278)):
        head = arm + UP*delta
        meshes["black-polymer"].box(head + UP*.087 + front*.214, right, front, (.235, .073, .31))
        active = location.get("active")
        material = "red-signal" if i == 0 and active == "red" else "green-signal" if i == 2 and active == "green" else "lens-off"
        meshes[material].column(head + front*.123, head + front*.150, .108, .101, sides=16, caps=True)


def lamps(meshes, street, side, station):
    offset = side*(street.drive_half+street.sidewalk*.53)
    base = street.point(station, offset, sidewalk=True)
    unit_right = np.array((street.right[0], 0., street.right[1]))
    unit_along = np.cross(unit_right, UP)
    mast = meshes["painted-steel"]
    upper = base + UP*6.65
    mast.column(base - UP*.07, upper, .097, .053, caps=True)
    mast.column(base - UP*.02, base + UP*.18, .14, .114, sides=8)
    shoulder = upper + UP*.51 - side*unit_right*.45
    head = shoulder + UP*.10 - side*unit_right*1.13
    mast.column(upper, shoulder, .052, .047, sides=8, caps=True)
    mast.column(shoulder, head, .046, .040, sides=8, caps=True)
    mast.box(head, unit_right, unit_along, (.66, .17, .27))
    meshes["luminaire"].box(head - UP*.091, unit_right, unit_along, (.48, .025, .20))


def cook(plan, output, asphalt):
    street = Street(plan)
    output.mkdir(parents=True, exist_ok=True)
    materials = output / "materials"
    materials.mkdir(exist_ok=True)
    curb_material = pressure_cast(materials, "curb-concrete", (121, 117, 108), .82)
    with Image.open(asphalt) as image:
        source = np.array(image.convert("RGB"), dtype=np.float32)
    assets, cutouts = [], []
    for identifier, atlas, windows, junction in (*main_surfaces(street), *side_surfaces(street)):
        folder = output / identifier
        folder.mkdir(exist_ok=True)
        surface = Mesh()
        curb_mesh = Mesh()
        for s0, s1, k0, k1, sidewalk in windows:
            grid(surface, street, (s0, s1, k0, k1), atlas, sidewalk, junction is not None)
            footprint = [street.xz(s, k).tolist() for s,k in ((s0,k0),(s1,k0),(s1,k1),(s0,k1))]
            heights = [street.road_height(s, k) for s in (s0, s1) for k in (k0, k1)]
            cutouts.append({"polygon_xz_m": footprint, "max_y_m": float(max(heights)+.52 if sidewalk else max(heights)+.48),
                            "asset_id": identifier})
            if not sidewalk:
                continue
            if junction is None:
                edge = k1 if k1 < 0. else k0
                curb(curb_mesh, street, s0, s1, edge, np.sign(edge))
            else:
                edge = s1 if s1 < junction.station else s0
                curb(curb_mesh, street, k0, k1, edge, np.sign(edge-junction.station), side_road=True)
        path = folder / "street.gltf"
        write_gltf(path, {"raised-paving-and-road": surface, "vertical-curb": curb_mesh},
                   {"raised-paving-and-road": road_textures(folder, street, atlas, source, junction),
                    "vertical-curb": curb_material})
        assets.append({"id": identifier, "path": path.relative_to(output).as_posix(), "voxel_cell_m": .32,
                       "visual_surface_texels": True, "visual_surface_fine_texels": True})

    props = furniture_materials(materials)
    prop_clusters = defaultdict(lambda: defaultdict(Mesh))
    for light in plan.get("traffic_signals", []):
        station, _ = street.coordinates(np.array(light["xz_m"], dtype=float))
        cluster = math.floor((station-street.start)/18.)
        fit_signal(prop_clusters[cluster], street, light)
    for lamp in plan.get("lamps", []):
        station = float(lamp["station_m"])
        cluster = math.floor((station-street.start)/18.)
        lamps(prop_clusters[cluster], street, float(lamp["side"]), station)
    for cluster, meshes in sorted(prop_clusters.items()):
        identifier = f"mk-nathan-street-furniture-{cluster:02d}"
        path = output / identifier / "furniture.gltf"
        write_gltf(path, meshes, props)
        assets.append({"id": identifier, "path": path.relative_to(output).as_posix(), "voxel_cell_m": .13,
                       "visual_surface_texels": True})

    anchor, bounds = plan["anchor"], plan["bounds_xz_m"]
    provenance = plan["provenance"] | {
        "asphalt_color": "Poly Haven aerial_asphalt_01, CC0, https://polyhaven.com/a/aerial_asphalt_01",
        "generated": "Pavement section, paint design, curb heights, concrete pattern, traffic pole luminaires and lenses.",
        "simulation": "Local presentation assets. Existing physical collision and sensor geometry are unmodified.",
    }
    write_json(output / "assets.json", {"format": "vsgraysim-oblique-patch-v1", "source_id": "mongkok-semantic-road",
                                       "anchor": anchor, "bounds_xz_m": bounds, "assets": assets,
                                       "provenance": provenance})
    write_json(output / "integration.json", {"anchor": anchor, "bounds_xz_m": bounds, "cutouts": cutouts,
                                             "road_length_m": float(street.end-street.start), "provenance": provenance})
    return len(assets)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--asphalt", default=ASPHALT, type=Path)
    args = parser.parse_args()
    plan = json.loads(args.plan.read_text(encoding="utf-8"))
    if plan.get("version") != 1:
        raise ValueError("Mong Kok road plans require version 1")
    count = cook(plan, args.out, args.asphalt)
    print(f"{count} local glTF assets in {args.out / 'assets.json'}")


if __name__ == "__main__":
    main()
