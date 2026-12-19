"""Render the Earth test's committed surface in Blender Cycles.

blender --background --factory-startup --python compare_cycles_material.py -- CAPTURE_DIR
"""
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Matrix, Vector


def blender_vector(values):
    east, up, south = values
    return Vector((east, -south, up))


def render_reference(directory, material_only=False, transmission_calibration=False):
    with (directory / "reference.json").open() as stream:
        data = json.load(stream)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 12
    scene.cycles.use_denoising = False
    scene.render.threads_mode = 'FIXED'
    scene.render.threads = 8
    scene.render.resolution_x = data["width"]
    scene.render.resolution_y = data["height"]
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"

    camera = bpy.data.objects.new("Earth camera", bpy.data.cameras.new("Earth camera"))
    scene.collection.objects.link(camera)
    eye, target, up = (blender_vector(data[key]) for key in ("eye", "center", "up"))
    forward = (target - eye).normalized()
    right = forward.cross(up).normalized()
    up = right.cross(forward)
    camera.matrix_world = Matrix((right, up, -forward)).transposed().to_4x4()
    camera.location = eye
    camera.data.sensor_fit = 'VERTICAL'
    camera.data.angle_y = data["fovy_radians"]
    scene.camera = camera

    sun_dir = blender_vector(data["sun_direction"])
    sun = bpy.data.objects.new("Earth sun", bpy.data.lights.new("Earth sun", 'SUN'))
    scene.collection.objects.link(sun)
    sun.rotation_euler = sun_dir.to_track_quat('Z', 'Y').to_euler()
    sun.data.angle = math.radians(.53)
    sun.data.energy = max(data["sun_light"])
    if sun.data.energy:
        sun.data.color = [value / sun.data.energy for value in data["sun_light"]]
    scene.world = bpy.data.worlds.new("Earth ambient reference")
    scene.world.use_nodes = True
    scene.world.node_tree.nodes.get("Background").inputs[0].default_value = (*data["ambient_light"], 1)

    mesh = bpy.data.meshes.new("Committed voxel surface")
    vertices = data["vertices"]
    positions = [blender_vector(v[0]) for v in vertices]
    indices = data["indices"]
    mesh.from_pydata(positions, [], [indices[i:i + 3] for i in range(0, len(indices), 3)])
    mesh.update()
    uvs = mesh.uv_layers.new(name="Atlas")
    for loop in mesh.loops:
        u, v = vertices[loop.vertex_index][2]
        uvs.data[loop.index].uv = (u, 1 - v)
    for polygon in mesh.polygons:
        polygon.use_smooth = True
    mesh.normals_split_custom_set_from_vertices([blender_vector(v[1]).normalized() for v in vertices])
    # A face attribute is the analytic derivative of position in the atlas U
    # direction. Neutral charts intentionally have no tangent direction.
    tangents = mesh.attributes.new("atlas_tangent", 'FLOAT_VECTOR', 'FACE')
    for polygon in mesh.polygons:
        a, b, c = polygon.vertices[:]
        ua, ub, uc = (Vector(vertices[i][2]) for i in (a, b, c))
        s, t = ub - ua, uc - ua
        determinant = s.x * t.y - s.y * t.x
        if abs(determinant) > 1.e-5 * max(s.length_squared, t.length_squared):
            dx = (positions[b] - positions[a]) * t.y - (positions[c] - positions[a]) * s.y
            tangents.data[polygon.index].vector = (dx * math.copysign(1, determinant)).normalized()
    target = bpy.data.objects.new(data["object"], mesh)
    scene.collection.objects.link(target)
    material = bpy.data.materials.new("Voxel PBR")
    material.use_nodes = True
    mesh.materials.append(material)
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()

    def connect(value, socket):
        if isinstance(value, bpy.types.NodeSocket):
            links.new(value, socket)
        else:
            socket.default_value = value

    def math_op(operation, a, b):
        node = nodes.new("ShaderNodeMath")
        node.operation = operation
        connect(a, node.inputs[0])
        connect(b, node.inputs[1])
        return node.outputs[0]

    def vector_op(operation, a, b=None):
        node = nodes.new("ShaderNodeVectorMath")
        node.operation = operation
        connect(a, node.inputs[0])
        if b is not None:
            connect(b, node.inputs["Scale" if operation == 'SCALE' else 1])
        return node.outputs["Value" if operation == 'DOT_PRODUCT' else "Vector"]

    def constant(rgb):
        node = nodes.new("ShaderNodeRGB")
        node.outputs[0].default_value = (*rgb, 1)
        return node.outputs[0]

    def texture(name, color_space, alpha=False):
        hdr = directory / f"{name}-atlas.pfm"
        if hdr.exists():
            import numpy as np
            sys.path.insert(0, str(Path(__file__).resolve().parent))
            from lighting_capture_io import read_pfm

            rgb = read_pfm(hdr)[::-1]
            height, width, _ = rgb.shape
            rgba = np.ones((height, width, 4), dtype=np.float32)
            rgba[..., :3] = rgb
            node = nodes.new("ShaderNodeTexImage")
            node.image = bpy.data.images.new(name, width, height, alpha=True, float_buffer=True)
            node.image.pixels.foreach_set(rgba.ravel())
            node.image.update()
            node.interpolation = 'Linear'
            node.extension = 'EXTEND'
            return node.outputs["Alpha" if alpha else "Color"]
        path = directory / f"{name}-atlas.png"
        if not path.exists():
            return None
        node = nodes.new("ShaderNodeTexImage")
        node.image = bpy.data.images.load(str(path))
        node.image.colorspace_settings.name = color_space
        if name == "mr":
            node.image.alpha_mode = "CHANNEL_PACKED"
        node.interpolation = 'Linear'
        node.extension = 'EXTEND'
        return node.outputs["Alpha" if alpha else "Color"]

    base = texture("base", "sRGB")
    tint = tuple(data["physical_material"]["color_rgba"][:3])
    if tint != (1, 1, 1):
        base = vector_op('MULTIPLY', base, tint)
    packed = nodes.new("ShaderNodeSeparateColor")
    connect(texture("mr", "Non-Color"), packed.inputs[0])
    ao, roughness, metallic = packed.outputs[:]
    emission = texture("emission", "Non-Color") or constant((0, 0, 0))

    geometry = nodes.new("ShaderNodeNewGeometry")
    geom_normal = geometry.outputs["Normal"]
    attribute = nodes.new("ShaderNodeAttribute")
    attribute.attribute_name = "atlas_tangent"
    t = attribute.outputs["Vector"]
    tangent = vector_op('NORMALIZE', vector_op('SUBTRACT', t,
                vector_op('SCALE', geom_normal, vector_op('DOT_PRODUCT', t, geom_normal))))
    normal = geom_normal
    bump = texture("normal", "Non-Color")
    if bump is not None:
        signed = vector_op('ADD', vector_op('SCALE', bump, 2), (-1, -1, -1))
        axes = nodes.new("ShaderNodeSeparateXYZ")
        connect(signed, axes.inputs[0])
        bitangent = vector_op('SCALE', vector_op('CROSS_PRODUCT', geom_normal, tangent),
                              data["tangent_bitangent_sign"])
        normal = vector_op('NORMALIZE', vector_op('ADD',
            vector_op('ADD', vector_op('SCALE', tangent, axes.outputs[0]),
                      vector_op('SCALE', bitangent, axes.outputs[1])),
            vector_op('SCALE', geom_normal, axes.outputs[2])))

    def camera_rgb(value):
        # Cycles' Camera transform uses positive depth. VSG eye space is
        # right-handed with positive Z toward the camera.
        vector = nodes.new("ShaderNodeCombineXYZ")
        for basis, socket in zip((right, up, -forward), vector.inputs):
            connect(vector_op('DOT_PRODUCT', basis, value), socket)
        return vector_op('ADD', vector_op('SCALE', vector.outputs[0], .5), (.5, .5, .5))

    pbr = nodes.new("ShaderNodeBsdfPrincipled")
    for name, value in (("Base Color", base), ("Normal", normal), ("Roughness", roughness),
                        ("Metallic", metallic), ("Emission Color", emission), ("Emission Strength", 1)):
        connect(value, pbr.inputs[name])
    if data.get("material_blend"):
        tag = math_op('ROUND', math_op('MULTIPLY', texture("mr", "Non-Color", alpha=True), 255), 0)
        sparse = math_op('MULTIPLY', math_op('GREATER_THAN', tag, 0), math_op('LESS_THAN', tag, 255))
        transmission = math_op('MULTIPLY', sparse, math_op('DIVIDE', math_op('MAXIMUM',
                               math_op('SUBTRACT', tag, 1), 0), 253))
        connect(transmission, pbr.inputs["Transmission Weight"])
    output = nodes.new("ShaderNodeOutputMaterial")
    if "lighting" in data and not material_only:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from cycles_lighting_layers import render_lighting

        render_lighting(directory, scene, data, target, sun, normal, pbr.outputs[0], transmission_calibration)
        return
    if "lighting" in data:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from cycles_lighting_layers import shared_sky
        _, transmission = shared_sky(directory, scene, data)
        sun.data.energy *= transmission
    diagnostic = nodes.new("ShaderNodeEmission")
    diffuse = vector_op('SCALE', base, math_op('MULTIPLY', .96, math_op('SUBTRACT', 1, metallic)))
    sun_cosine = math_op('MAXIMUM', 0, vector_op('DOT_PRODUCT', normal, sun_dir))
    channels = {"shaded": None, "base": base, "normal": camera_rgb(normal),
                "tangent": camera_rgb(tangent), "geometry-normal": camera_rgb(geom_normal),
                "roughness": roughness, "metalness": metallic, "emission": emission, "occlusion": ao,
                "sun-diffuse": vector_op('SCALE', diffuse, sun_cosine)}
    for name, channel in channels.items():
        scene.view_settings.view_transform = 'AgX' if channel is None else 'Standard'
        scene.view_settings.look = 'None'
        scene.view_settings.exposure = math.log2(data.get("lighting", {}).get("exposure", 1)) if channel is None else 0
        if channel is None:
            connect(pbr.outputs[0], output.inputs["Surface"])
        else:
            connect(channel, diagnostic.inputs["Color"])
            connect(diagnostic.outputs[0], output.inputs["Surface"])
        scene.render.filepath = str(directory / f"cycles-{name}.png")
        bpy.ops.render.render(write_still=True)


if __name__ == "__main__":
    options = sys.argv[sys.argv.index("--") + 1:]
    render_reference(Path(options[0]).resolve(), material_only="--material-only" in options[1:],
                     transmission_calibration="--transmission-calibration" in options[1:])
