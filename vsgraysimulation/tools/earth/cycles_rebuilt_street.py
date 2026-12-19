"""Render the rebuilt foreground source assets in Blender Cycles.

blender -b --factory-startup --python-exit-code 1 --python cycles_rebuilt_street.py
    -- CAPTURE_PLAN.json FRAME.txt OUTPUT --manifest SEMANTIC_ASSETS.json

The source manifests use the native local east/up/south coordinates in metres.
The world is a gradient approximation of the native sky, and this diagnostic
loads only the source assets listed in the manifests. The three native captures
are the comparison that controls for lighting and background geometry.
"""

import argparse
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Vector
import numpy as np


def enu(values):
    east, up, south = values
    return Vector((east, -south, up))


def load_assets(manifests):
    anchor = None
    ids = set()
    paths = []
    for manifest_path in manifests:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        chart = manifest["anchor"]
        if anchor is not None and not np.allclose(chart, anchor, rtol=0.0, atol=1e-8):
            raise ValueError(f"{manifest_path} uses a different local chart")
        anchor = chart
        for asset in manifest["assets"]:
            name = asset["id"]
            if name in ids:
                raise ValueError(f"duplicate asset ID {name}")
            ids.add(name)
            path = (manifest_path.parent / asset["path"]).resolve(strict=True)
            if path.suffix.lower() in (".gltf", ".glb"):
                bpy.ops.import_scene.gltf(filepath=str(path))
            elif path.suffix.lower() == ".obj":
                bpy.ops.wm.obj_import(filepath=str(path), forward_axis='NEGATIVE_Z', up_axis='Y')
            else:
                raise ValueError(f"unsupported Cycles source asset {path}")
            paths.append(str(path))
    if not paths or not any(obj.type == 'MESH' for obj in bpy.context.scene.objects):
        raise ValueError("no mesh assets were imported")
    return anchor, paths


def receipt_vector(receipt, field, fallback):
    return tuple(map(float, receipt[field].split())) if field in receipt else fallback


def assign_lighting(scene, receipt):
    sun_direction = enu(receipt_vector(receipt, "sun", ())).normalized()
    native_light_available = "sunlight" in receipt
    scale = float(receipt.get("solar-irradiance-scale", "1"))
    sunlight = receipt_vector(receipt, "sunlight", (scale, scale * .90, scale * .75))
    horizon = receipt_vector(receipt, "sky-horizon", (.65, .72, .79))
    zenith = receipt_vector(receipt, "sky-zenith", (.22, .41, .70))
    sun_angle = 2 * float(receipt.get("sun-angular-radius", ".00465"))
    sun = bpy.data.objects.new("Native sun direction", bpy.data.lights.new("Street sun", 'SUN'))
    scene.collection.objects.link(sun)
    sun.rotation_euler = sun_direction.to_track_quat('Z', 'Y').to_euler()
    sun.data.angle = sun_angle
    sun.data.energy = max(sunlight)
    if sun.data.energy > 0:
        sun.data.color = tuple(v / sun.data.energy for v in sunlight)

    width, height = 256, 128
    height_above_horizon = np.sin((np.arange(height) + .5) / height * np.pi - np.pi / 2)
    sky_weight = np.clip(height_above_horizon, 0., 1.).reshape(-1, 1) ** .55
    bounce = np.where(height_above_horizon >= 0., 1., .15 + .85 * np.exp(height_above_horizon * 14.))
    rows = ((1 - sky_weight) * np.asarray(horizon) + sky_weight * np.asarray(zenith)) * bounce[:, None]
    sky = np.ones((height, width, 4), dtype=np.float32)
    sky[..., :3] = rows[:, None, :]
    sky_image = bpy.data.images.new("Approximate Vulkan sky gradient", width, height, alpha=True, float_buffer=True)
    sky_image.pixels.foreach_set(sky.ravel())
    sky_image.update()
    scene.world = bpy.data.worlds.new("Street sky reference")
    scene.world.use_nodes = True
    nodes, links = scene.world.node_tree.nodes, scene.world.node_tree.links
    environment = nodes.new("ShaderNodeTexEnvironment")
    environment.image = sky_image
    links.new(environment.outputs["Color"], nodes.get("Background").inputs["Color"])
    return {"sun_direction_east_up_south": receipt["sun"], "sun_rgb": sunlight,
            "native_sun_rgb_available": native_light_available,
            "sky_mode": "Approximate horizon-to-zenith environment, excluding native volume clouds and fog",
            "native_sky_gradient_rgb_available": "sky-horizon" in receipt and "sky-zenith" in receipt}


def display_preview(hdr_path, output, width, height, exposure):
    image = bpy.data.images.load(str(hdr_path))
    data = np.empty(width * height * 4, dtype=np.float32)
    image.pixels.foreach_get(data)
    linear = np.clip(data.reshape(height, width, 4)[::-1, :, :3] * exposure, 0, 65504)
    mapped = np.clip(linear * (2.51 * linear + .03) / (linear * (2.43 * linear + .59) + .14), 0, 1)
    srgb = np.where(mapped <= .0031308, 12.92 * mapped, 1.055 * np.power(mapped, 1 / 2.4) - .055)
    rgb = np.rint(srgb * 255).astype(np.uint8)
    with output.open("wb") as stream:
        stream.write(f"P6\n{width} {height}\n255\n".encode("ascii"))
        stream.write(rgb.tobytes())


def main(args):
    plan = json.loads(args.plan.read_text(encoding="utf-8"))
    receipt = dict(line.split(" ", 1) for line in args.receipt.read_text(encoding="utf-8").splitlines() if " " in line)
    if float(receipt["exposure"]) != float(plan["exposure"]):
        raise ValueError("native frame and camera plan use different exposures")
    width, height = map(int, receipt["size"].split())
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    anchor, loaded = load_assets(args.manifest)
    lighting = assign_lighting(scene, receipt)
    camera = bpy.data.objects.new("Matched street camera", bpy.data.cameras.new("Street camera"))
    scene.collection.objects.link(camera)
    camera.location = enu(plan["eye_m"])
    camera.rotation_euler = (enu(plan["target_m"]) - camera.location).to_track_quat('-Z', 'Y').to_euler()
    camera.data.sensor_fit = 'VERTICAL'
    camera.data.angle_y = math.radians(plan["fov_y"])
    camera.data.clip_start = .1
    camera.data.clip_end = 50_000_000.
    scene.camera = camera
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = args.samples
    scene.cycles.use_denoising = True
    scene.render.threads_mode = 'FIXED'
    scene.render.threads = args.threads
    scene.render.resolution_x, scene.render.resolution_y = width, height
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "OPEN_EXR"
    scene.render.image_settings.color_depth = "32"
    scene.view_settings.view_transform = "Raw"
    scene.view_settings.look = "None"
    scene.view_settings.exposure = 0.

    args.output.mkdir(parents=True)
    exr = args.output / "blender-cycles.exr"
    scene.render.filepath = str(exr.resolve())
    bpy.ops.render.render(write_still=True)
    display_preview(exr, args.output / "blender-cycles.ppm", width, height, float(plan["exposure"]))
    result = {"engine": "Blender Cycles", "blender": bpy.app.version_string, "samples": args.samples,
              "assets": loaded, "anchor": anchor, "size": [width, height], "plan": plan, "lighting": lighting,
              "output_scope": "Reconstructed source assets only, matching Vulkan camera and display curve"}
    (args.output / "reference.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path)
    parser.add_argument("receipt", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--manifest", action="append", type=Path, required=True)
    parser.add_argument("--samples", type=int, default=16)
    parser.add_argument("--threads", type=int, default=8)
    main(parser.parse_args(sys.argv[sys.argv.index("--") + 1:]))
