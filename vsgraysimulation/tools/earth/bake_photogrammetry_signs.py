#!/usr/bin/env python3
"""Bake locally authored signs as depth-tested glTF display assets.

Coordinates are local east/up/south metres. Input photographs remain separate
from the scene spec. The resulting manifest is an append-display input for
vsgraysim_native_export; the signs contribute no voxel occupancy or collision.
"""
import argparse
from functools import lru_cache
import json
import math
from pathlib import Path
import re
import subprocess

import numpy as np
from PIL import Image, ImageDraw, ImageFont


UP = np.array((0., 1., 0.))
KINDS = {"street", "billboard", "photograph"}
PHOTO_FILTER = Image.Resampling.BICUBIC


def save_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


@lru_cache(maxsize=None)
def resolve_font(weight):
    path, index = subprocess.check_output(
        ["fc-match", "-f", "%{file}\t%{index}", f"Noto Sans CJK HK:style={weight}"], text=True
    ).split("\t")
    return path, int(index)


def draw_text(draw, message, region, color, weight="Bold"):
    if not message:
        return
    x, y, width, height = region
    path, index = resolve_font(weight)
    size = max(1, int(height))
    while True:
        font = ImageFont.truetype(path, size, index=index)
        left, top, right, bottom = draw.textbbox((0, 0), message, font=font)
        text_width, text_height = right - left, bottom - top
        scale = min(width / max(1, text_width), height / max(1, text_height))
        if scale >= 1 or size == 1:
            break
        size = max(1, int(size * scale * .98))

    draw.text(
        (x + (width - text_width) / 2 - left, y + (height - text_height) / 2 - top),
        message, fill=color, font=font,
    )


def face_image(spec, photo_root):
    kind = spec["kind"]
    if kind == "photograph":
        photo = spec["photo"]
        with Image.open(photo_root / photo["path"]) as source:
            return source.convert("RGB").transform(
                tuple(photo["output_size"]), Image.Transform.QUAD,
                [coordinate for point in photo["quad_ul_ll_lr_ur"] for coordinate in point],
                PHOTO_FILTER,
            )

    width_m, height_m = spec["size_m"]
    resolution = 2048 if kind == "billboard" else 1024
    width, height = (max(64, round(value * resolution / max(width_m, height_m)))
                     for value in (width_m, height_m))
    image = Image.new("RGB", (width, height), "#edebde")
    draw = ImageDraw.Draw(image)
    if kind == "street":
        pad = max(2, int(height * .029))
        draw.rounded_rectangle((pad, pad, width - pad - 1, height - pad - 1),
                               radius=int(height * .065), outline="#171b19",
                               width=max(2, int(height * .026)))
        draw_text(draw, spec["label"], (width * .075, height * .49, width * .85, height * .40), "#171b19")
        draw_text(draw, spec["subtitle"], (width * .075, height * .13, width * .85, height * .255),
                  "#171b19", "Regular")
    else:
        for row in range(height):
            fraction = row / max(1, height - 1)
            draw.line((0, row, width, row),
                      fill=(34 + int(36 * fraction), 18 + int(7 * fraction), 22 + int(18 * fraction)))
        margin = min(width, height) * .06
        draw.rounded_rectangle((margin, margin, width - margin, height - margin), radius=margin * .22,
                               outline="#a1704b", width=max(1, int(margin * .12)))
        draw.line((width * .29, height * .60, width * .71, height * .60),
                  fill="#c8a474", width=max(1, int(margin * .10)))
        draw_text(draw, spec["label"], (width * .12, height * .16, width * .76, height * .32), "#ffe6ad")
        draw_text(draw, spec["subtitle"], (width * .10, height * .70, width * .80, height * .13),
                  "#ffe6ad", "Regular")
    return image


class Mesh:
    def __init__(self):
        self.vertices = []
        self.indices = []

    def polygon(self, positions, normal, uv=None):
        if uv is None:
            uv = [(0., 0.)] * len(positions)
        start = len(self.vertices)
        self.vertices.extend((*position, *normal, *texcoord) for position, texcoord in zip(positions, uv))
        for index in range(1, len(positions) - 1):
            self.indices.extend((start, start + index, start + index + 1))

    def box(self, center, right, up, normal, size):
        half_width, half_height, half_depth = (extent * .5 for extent in size)
        faces = (
            (right, up, normal, half_width, half_height, half_depth),
            (up, right, -normal, half_height, half_width, half_depth),
            (normal, up, -right, half_depth, half_height, half_width),
            (up, normal, right, half_height, half_depth, half_width),
            (right, normal, -up, half_width, half_depth, half_height),
            (normal, right, up, half_depth, half_width, half_height),
        )
        for axis_x, axis_y, face_normal, extent_x, extent_y, depth in faces:
            origin = center + face_normal * depth
            x, y = axis_x * extent_x, axis_y * extent_y
            self.polygon((origin - x - y, origin + x - y, origin + x + y, origin - x + y), face_normal)

    def pole(self, base, top, radius):
        radial = [np.array((math.cos(i * math.tau / 14), 0., math.sin(i * math.tau / 14))) for i in range(14)]
        for index, a in enumerate(radial):
            b = radial[(index + 1) % len(radial)]
            normal = (a + b) / np.linalg.norm(a + b)
            self.polygon((base + a * radius, top + a * radius, top + b * radius, base + b * radius), normal)


def build_meshes(spec):
    width, height = spec["size_m"]
    center = np.array(spec["center_m"])
    axis = np.array(spec["normal"])
    normal = axis / np.linalg.norm(axis)
    right = np.cross(UP, normal)
    thickness = spec.get("thickness_m", .025)
    panel = Mesh()
    frame = Mesh()

    def face(origin, axis_x, face_normal):
        x, y = axis_x * width * .5, UP * height * .5
        panel.polygon((origin - x - y, origin + x - y, origin + x + y, origin - x + y), face_normal,
                      ((.006, .994), (.994, .994), (.994, .006), (.006, .006)))

    face(center, right, normal)
    if spec.get("both_faces", False):
        face(center - normal * thickness, -right, -normal)
    frame.box(center - normal * thickness * .5, right, UP, normal,
              (width + thickness * .14, height + thickness * .14, thickness - .003))
    if "mount_depth_m" in spec:
        depth = spec["mount_depth_m"]
        for side in (-1, 1):
            for level in (-1, 1):
                mount = center + side * right * width * .38 + level * UP * height * .35
                frame.box(mount - normal * (thickness + depth * .5), right, UP, normal, (.11, .13, depth))
    if "ground_m" in spec:
        base = center - normal * (thickness + .043)
        top = base.copy()
        base[1] = spec["ground_m"] - .03
        top[1] = center[1] + height * .31
        frame.pole(base, top, spec.get("pole_radius_m", .035))

    return panel, frame


def write_asset(output, spec, photo_root):
    face_image(spec, photo_root).save(output / "face.png")
    blob = bytearray()
    views, accessors, primitives = [], [], []
    for material, mesh in enumerate(build_meshes(spec)):
        vertices = np.asarray(mesh.vertices, dtype="<f4")
        indices = np.asarray(mesh.indices, dtype="<u4")
        vertex_offset = len(blob)
        blob.extend(vertices.tobytes())
        index_offset = len(blob)
        blob.extend(indices.tobytes())
        base_view = len(views)
        views.extend((
            {"buffer": 0, "byteOffset": vertex_offset, "byteLength": vertices.nbytes,
             "byteStride": 32, "target": 34962},
            {"buffer": 0, "byteOffset": index_offset, "byteLength": indices.nbytes, "target": 34963},
        ))
        accessor = len(accessors)
        for byte_offset, kind in ((0, "VEC3"), (12, "VEC3"), (24, "VEC2")):
            record = {"bufferView": base_view, "byteOffset": byte_offset, "componentType": 5126,
                      "count": len(vertices), "type": kind}
            if byte_offset == 0:
                record.update(min=vertices[:, :3].min(axis=0).tolist(), max=vertices[:, :3].max(axis=0).tolist())
            accessors.append(record)
        accessors.append({"bufferView": base_view + 1, "byteOffset": 0, "componentType": 5125,
                          "count": len(indices), "type": "SCALAR"})
        primitives.append({"attributes": {"POSITION": accessor, "NORMAL": accessor + 1, "TEXCOORD_0": accessor + 2},
                           "indices": accessor + 3, "material": material, "mode": 4})

    face_material = {"name": "Sign face", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0},
                     "metallicFactor": 0., "roughnessFactor": .91}}
    emission = spec.get("emission", 0.)
    if emission > 0:
        face_material["emissiveTexture"] = {"index": 0}
        face_material["emissiveFactor"] = [emission] * 3
    mount_material = {"name": "Mount", "pbrMetallicRoughness": {"baseColorFactor": [.15, .16, .15, 1.],
                      "metallicFactor": .20, "roughnessFactor": .80}}
    gltf = {
        "asset": {"version": "2.0", "generator": "Photogrammetry sign baker"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"name": spec["id"], "primitives": primitives}],
        "materials": [face_material, mount_material],
        "textures": [{"source": 0}], "images": [{"uri": "face.png"}],
        "buffers": [{"byteLength": len(blob), "uri": "sign.bin"}],
        "bufferViews": views, "accessors": accessors,
    }
    (output / "sign.bin").write_bytes(blob)
    save_json(output / "sign.gltf", gltf)


def validate(signs):
    ids = set()
    for sign in signs:
        identifier = sign["id"]
        center, normal, size = sign["center_m"], sign["normal"], sign["size_m"]
        if not re.fullmatch(r"sign-[a-z0-9-]{1,60}", identifier) or identifier in ids:
            raise ValueError(f"invalid or duplicate sign ID {identifier}")
        if (len(center) != 3 or len(normal) != 3 or len(size) != 2
                or not all(math.isfinite(value) for value in (*center, *normal, *size))
                or min(size) <= 0 or normal[1] != 0 or math.hypot(normal[0], normal[2]) < 1e-8
                or sign["kind"] not in KINDS or not sign["source"]):
            raise ValueError(f"invalid geometry, kind or source for {identifier}")
        if sign["kind"] == "photograph":
            photo_path = Path(sign["photo"]["path"])
            if photo_path.is_absolute() or ".." in photo_path.parts:
                raise ValueError(f"photo path must be relative to the photo root for {identifier}")
        ids.add(identifier)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("spec", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--photo-root", type=Path, help="directory containing source photographs")
    args = parser.parse_args()

    authored = json.loads(args.spec.read_text(encoding="utf-8"))
    anchor = authored["anchor"]
    if len(anchor) != 4 or not all(math.isfinite(value) for value in anchor):
        raise ValueError("scene anchor requires finite latitude, longitude, height and heading")
    signs = authored["signs"]
    validate(signs)
    args.output.mkdir(parents=True, exist_ok=True)
    manifest = []
    for sign in signs:
        identifier = sign["id"]
        directory = args.output / identifier
        directory.mkdir(exist_ok=True)
        write_asset(directory, sign, args.photo_root or args.spec.parent)
        manifest.append({"id": identifier, "path": f"{identifier}/sign.gltf"})
    save_json(args.output / "assets.json", {"format": "vsgraysim-display-assets-v1", "anchor": anchor,
                                          "assets": manifest})
    save_json(args.output / "provenance.json", authored)
    print(args.output / "assets.json")


if __name__ == "__main__":
    main()
