"""Cycles reference for a committed Earth lighting capture."""
import json
import math
from pathlib import Path
from tempfile import TemporaryDirectory

import bpy
import numpy as np

from lighting_capture_io import read_pfm, write_pfm


def enu(values):
    east, up, south = values
    return [east, -south, up]


def sample_sky(image, directions):
    """Sample the native upper-hemisphere atlas using its Vulkan sampler."""
    height, width, _ = image.shape
    az = np.arctan2(directions[..., 1], directions[..., 0]) / (2 * np.pi)
    el = np.arcsin(np.clip(directions[..., 2], 0, 1)) * 2 / np.pi
    x, y = az * width - .5, el * height - .5
    ix, iy = np.floor(x).astype(int), np.floor(y).astype(int)
    u, v = (x - ix)[..., None], (y - iy)[..., None]
    left, right = ix % width, (ix + 1) % width
    bottom, top = np.clip(iy, 0, height - 1), np.clip(iy + 1, 0, height - 1)
    return ((image[bottom, left] * (1-u) + image[bottom, right] * u) * (1-v) +
            (image[top, left] * (1-u) + image[top, right] * u) * v)


def shared_sky(directory, scene, data):
    lighting = data["lighting"]
    axes = np.array([enu(axis) for axis in lighting["sky_axes"]]).T
    native = read_pfm(directory / "sky-radiance.pfm")
    opacity = read_pfm(directory / "sky-opacity.pfm")
    width, height = native.shape[1] * 4, native.shape[0] * 4
    azimuth = np.pi - (np.arange(width) + .5) * 2 * np.pi / width
    elevation = ((np.arange(height) + .5) / height - .5) * np.pi
    azimuth, elevation = np.meshgrid(azimuth, elevation)
    directions = np.stack((np.cos(azimuth)*np.cos(elevation),
                           np.sin(azimuth)*np.cos(elevation), np.sin(elevation)), axis=-1) @ axes
    coverage = np.clip(.5 + directions[..., 2:3] * native.shape[0] * 2 / np.pi, 0, 1)
    sky = sample_sky(native, directions) * coverage
    image = bpy.data.images.new("Captured Vulkan HDR sky", width, height, alpha=True, float_buffer=True)
    rgba = np.ones((height, width, 4), dtype=np.float32)
    rgba[..., :3] = sky
    image.pixels.foreach_set(rgba.ravel())
    image.update()
    environment = scene.world.node_tree.nodes.new("ShaderNodeTexEnvironment")
    environment.image = image
    environment.projection = "EQUIRECTANGULAR"
    background = scene.world.node_tree.nodes.get("Background")
    scene.world.node_tree.links.new(environment.outputs["Color"], background.inputs["Color"])
    sun = np.asarray(enu(data["sun_direction"])) @ axes
    transmission = float(np.clip(1 - sample_sky(opacity, sun)[0], .02, 1))
    return background, transmission


def context_material(directory, description):
    material = bpy.data.materials.new(description["object"])
    material.use_nodes = True
    nodes, links = material.node_tree.nodes, material.node_tree.links
    surface = nodes.get("Principled BSDF")
    surface.inputs["Metallic"].default_value = 0
    surface.inputs["Roughness"].default_value = .86
    surface.inputs["Base Color"].default_value = description["tint"]
    if description["terrain"]:
        surface.inputs["Specular IOR Level"].default_value = 0
    for suffix in ("base", "mr"):
        path = directory / f'{description["mesh"]}-{suffix}.png'
        if not path.exists():
            continue
        image = nodes.new("ShaderNodeTexImage")
        image.image = bpy.data.images.load(str(path), check_existing=True)
        image.image.colorspace_settings.name = "sRGB" if suffix == "base" else "Non-Color"
        image.extension = "EXTEND"
        if suffix == "base":
            multiply = nodes.new("ShaderNodeVectorMath")
            multiply.operation = "MULTIPLY"
            multiply.inputs[1].default_value = description["tint"][:3]
            links.new(image.outputs["Color"], multiply.inputs[0])
            links.new(multiply.outputs[0], surface.inputs["Base Color"])
        else:
            channels = nodes.new("ShaderNodeSeparateColor")
            links.new(image.outputs["Color"], channels.inputs[0])
            links.new(channels.outputs[1], surface.inputs["Roughness"])
            links.new(channels.outputs[2], surface.inputs["Metallic"])
    return material


def load_context(directory, scene, data):
    for description in data["lighting"]["geometry"]:
        if description["object"] == data["object"]:
            continue
        with (directory / (description["mesh"] + ".bin")).open("rb") as stream:
            vertices = np.fromfile(stream, dtype=np.float32, count=description["vertices"]*8).reshape(-1, 8)
            triangles = np.fromfile(stream, dtype=np.uint32, count=description["indices"]).reshape(-1, 3)
        mesh = bpy.data.meshes.new(description["object"])
        positions = vertices[:, [0, 2, 1]].copy()
        positions[:, 1] *= -1
        mesh.from_pydata(positions.tolist(), [], triangles.tolist())
        mesh.update()
        uv = mesh.uv_layers.new(name="Atlas")
        indices = np.empty(len(mesh.loops), dtype=np.int32)
        mesh.loops.foreach_get("vertex_index", indices)
        coordinates = vertices[indices, 6:8]
        coordinates[:, 1] = 1 - coordinates[:, 1]
        uv.uv.foreach_set("vector", coordinates.ravel())
        mesh.polygons.foreach_set("use_smooth", np.ones(len(mesh.polygons), dtype=bool))
        if description["normals"]:
            normals = vertices[:, [3, 5, 4]].copy()
            normals[:, 1] *= -1
            mesh.normals_split_custom_set_from_vertices(normals.tolist())
        obj = bpy.data.objects.new(description["object"], mesh)
        scene.collection.objects.link(obj)
        mesh.materials.append(context_material(directory, description))


def path_passes(scene, folder, passes):
    """Read Cycles' compositor passes as float EXR without the view transform."""
    scene.use_nodes = True
    tree = scene.node_tree
    tree.nodes.clear()
    layer = tree.nodes.new("CompositorNodeRLayers")
    output = tree.nodes.new("CompositorNodeOutputFile")
    output.base_path = str(folder)
    output.format.file_format = "OPEN_EXR"
    output.format.color_depth = '32'
    output.file_slots.clear()
    for channel in passes:
        slot = output.file_slots.new(channel)
        tree.links.new(layer.outputs[channel], slot)
    bpy.ops.render.render()
    result = {}
    for channel in passes:
        image = bpy.data.images.load(str(next(folder.glob(f"{channel}*.exr"))))
        buffer = np.empty(len(image.pixels), dtype=np.float32)
        image.pixels.foreach_get(buffer)
        result[channel] = buffer.reshape(image.size[1], image.size[0], image.channels)[::-1, :, :3].copy()
        bpy.data.images.remove(image)
    return result


def render_lighting(directory, scene, data, target, sun, target_normal, pbr_output, transmission_calibration=False):
    load_context(directory, scene, data)
    target.pass_index = 1
    scene.view_settings.view_transform = "Raw"
    scene.cycles.samples = 64
    scene.cycles.max_bounces = 5
    scene.cycles.diffuse_bounces = 4
    scene.cycles.glossy_bounces = 4
    scene.cycles.sample_clamp_direct = 0
    scene.cycles.sample_clamp_indirect = 0
    layer = scene.view_layers[0]
    for channel in ("diffuse_direct", "diffuse_indirect", "diffuse_color", "glossy_direct",
                    "glossy_indirect", "glossy_color", "object_index", "emit"):
        setattr(layer, f"use_pass_{channel}", True)
    background, transmission = shared_sky(directory, scene, data)
    sun.data.angle = data["lighting"]["sun_angular_diameter"]
    energy = sun.data.energy * transmission
    scene.world.cycles.sampling_method = "AUTOMATIC"
    target.active_material.node_tree.links.new(pbr_output, target.active_material.node_tree.nodes.get(
        "Material Output").inputs["Surface"])
    components = ("DiffDir", "DiffInd", "DiffCol", "GlossDir", "GlossInd", "GlossCol", "Emit", "IndexOB", "Alpha")
    if data.get("material_blend"):
        for name in ("transmission_direct", "transmission_indirect", "transmission_color"):
            setattr(layer, f"use_pass_{name}", True)
        components += ("TransDir", "TransInd", "TransCol")
    with TemporaryDirectory(prefix="cycles-light-") as temporary:
        raw = Path(temporary)
        sun.data.energy = energy
        background.inputs["Strength"].default_value = 0
        sun_only = path_passes(scene, raw / "sun", components)
        sun.data.energy = 0
        background.inputs["Strength"].default_value = 1
        sky_only = path_passes(scene, raw / "sky", components)

        sun.data.energy = 1
        sun.data.color = (1, 1, 1)
        background.inputs["Strength"].default_value = 0
        tree = target.active_material.node_tree
        diffuse = tree.nodes.new("ShaderNodeBsdfDiffuse")
        diffuse.inputs["Color"].default_value = (1, 1, 1, 1)
        diffuse.inputs["Roughness"].default_value = 0
        tree.links.new(target_normal, diffuse.inputs["Normal"])
        tree.links.new(diffuse.outputs[0], tree.nodes.get("Material Output").inputs["Surface"])
        shadow_direct = path_passes(scene, raw / "shadow", ("DiffDir",))["DiffDir"]
        if transmission_calibration and data.get("material_blend"):
            background.inputs["Strength"].default_value = 1
            sun.data.energy = energy
            maximum = max(data["sun_light"])
            sun.data.color = tuple(component / maximum for component in data["sun_light"]) if maximum else (1, 1, 1)
            scene.render.film_transparent = False
            target.hide_render = True
            opaque = path_passes(scene, raw / "opaque-background", ("Image",))["Image"]
            write_pfm(directory / "cycles-opaque-background.pfm", opaque)

            for obj in scene.objects:
                if obj != target and obj.type == 'MESH':
                    obj.hide_render = True
            target.hide_render = False
            tree.links.new(pbr_output, tree.nodes.get("Material Output").inputs["Surface"])
            sun.data.energy = 0
            for link in list(background.inputs["Color"].links):
                scene.world.node_tree.links.remove(link)
            background.inputs["Color"].default_value = (1, 1, 1, 1)
            uniform_pass = path_passes(scene, raw / "uniform", ("TransDir", "TransInd", "TransCol"))
            uniform_transmission = (uniform_pass["TransDir"] + uniform_pass["TransInd"]) * uniform_pass["TransCol"]
            write_pfm(directory / "cycles-unit-glass-transmission.pfm", uniform_transmission)
            if not data.get("glass_slab", {}).get("thickness_m"):
                # Cycles applies sqrt(base color) at each interface. On this
                # single-surface test, supply the full glTF tint via color².
                # The unit world isolates absorption from ray direction.
                base = pbr_output.node.inputs["Base Color"]
                squared = tree.nodes.new("ShaderNodeVectorMath")
                squared.operation = "MULTIPLY"
                for socket in squared.inputs[:2]:
                    if base.is_linked:
                        tree.links.new(base.links[0].from_socket, socket)
                    else:
                        socket.default_value = base.default_value[:3]
                tree.links.new(squared.outputs["Vector"], base)
                thin = path_passes(scene, raw / "unit-thin", ("TransDir", "TransInd", "TransCol"))
                write_pfm(directory / "cycles-unit-thin-glass-transmission.pfm",
                          (thin["TransDir"] + thin["TransInd"]) * thin["TransCol"])

    def term(part, light, kind):
        return part[light + kind] * part[light + "Col"]

    sun_direct = term(sun_only, "Diff", "Dir") + term(sun_only, "Gloss", "Dir")
    sky_diffuse = term(sky_only, "Diff", "Dir")
    local_diffuse = term(sun_only, "Diff", "Ind") + term(sky_only, "Diff", "Ind")
    reflection = sum(term(part, "Gloss", "Ind") for part in (sun_only, sky_only)) + term(sky_only, "Gloss", "Dir")
    emission = sun_only["Emit"]
    outputs = {
        "sun-direct": sun_direct, "sky-diffuse": sky_diffuse, "local-diffuse": local_diffuse,
        "environment-specular": reflection, "emission": emission,
        "lighting-total": sun_direct + sky_diffuse + local_diffuse + reflection + emission,
        "target-mask": sun_only["IndexOB"][..., :1],
        "opaque-mask": sun_only["Alpha"][..., :1],
        "shadow-lambert": shadow_direct,
    }
    if data.get("material_blend"):
        transmitted = sum(term(part, "Trans", kind) for part in (sun_only, sky_only) for kind in ("Dir", "Ind"))
        outputs["transmission"] = transmitted
        outputs["glass-transmission"] = transmitted
        outputs["glass-reflection"] = reflection + term(sun_only, "Gloss", "Dir")
        outputs["lighting-total"] += transmitted
    for name, pixels in outputs.items():
        write_pfm(directory / f"cycles-{name}.pfm", pixels)
    (directory / "cycles-lighting.json").write_text(json.dumps({
        "blender": bpy.app.version_string, "samples": scene.cycles.samples, "sun_cloud_transmission": transmission,
        "solar_rgb": [component * transmission for component in data["sun_light"]],
        "source_sky": "sky-radiance.pfm",
        "exposure": data["lighting"]["exposure"]
    }, indent=2) + "\n")
