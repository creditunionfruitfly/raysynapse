# SPDX-License-Identifier: MIT
"""Make the same small studio for Cycles and the D3D12 still camera.

Run Blender in background mode with --factory-startup --python-exit-code 1
--python examples/kit-check/path-reference.py -- <fresh directory>.
"""
from math import pi, tan
from pathlib import Path
from struct import pack
import sys

import bpy


def make_mesh(name, colour, emission=(0, 0, 0), metal=0, rough=.88):
    obj = bpy.context.object
    obj.name = name
    material = bpy.data.materials.new(name)
    material.use_nodes = True
    node = material.node_tree.nodes.get("Principled BSDF")
    node.inputs["Base Color"].default_value = (*colour, 1)
    node.inputs["Metallic"].default_value = metal
    node.inputs["Roughness"].default_value = rough
    if any(emission):
        node.inputs["Emission Color"].default_value = (*emission, 1)
        node.inputs["Emission Strength"].default_value = 1
    if metal == 0:
        node.inputs["Specular IOR Level"].default_value = 0
    obj.data.materials.append(material)
    return obj


def studio(folder):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    # Six emissive sides. The green side and amber ceiling are visible
    # through reflections and diffuse interreflection on the three spheres.
    for axis, size in enumerate((6., 6., 4.)):
        for side in (-1, 1):
            radiance = (.9, .92, .96)
            if axis == 0 and side < 0:
                radiance = (.31, .83, .59)
            if axis == 2:
                radiance = (1., .84, .58) if side > 0 else (.12, .11, .1)
            location = [0., 0., 0.]
            location[axis] = side * size
            bpy.ops.mesh.primitive_plane_add(size=16, location=location)
            obj = make_mesh(f"Light {axis} {side}", (0, 0, 0), radiance)
            obj.rotation_euler = ((0, -side * pi / 2, 0), (side * pi / 2, 0, 0),
                                  (0, 0, 0) if side < 0 else (pi, 0, 0))[axis]
    bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, -1.3))
    make_mesh("Plinth", (.37, .35, .31)).scale = (6.4, 4., .4)
    # Y up in glTF. The floor is at -1.10, spheres sit on it.
    for name, x, y, r, pigment, metal, roughness in [
        ("Glaze", -1.55, 0, .68, (.013, .26, .45), 0, .84),
        ("Alloy", 0., .27, .97, (.78, .59, .46), 1, .28),
        ("Vermilion", 1.59, -.16, .61, (.82, .10, .035), 0, .77),
    ]:
        bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=32, radius=r,
                                             location=(x, y, -1.1 + r))
        make_mesh(name, pigment, metal=metal, rough=roughness)
        bpy.ops.object.shade_smooth()
    model = str(folder / "studio.glb")
    bpy.ops.export_scene.gltf(filepath=model, export_format="GLB", export_animations=False,
                              export_yup=True, export_apply=True)
    # Never render the pre-export version as a substitute for the glTF.
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=model)
    assert len([o for o in bpy.context.scene.objects if o.type == 'MESH']) == 10


def photograph(folder):
    bpy.ops.object.camera_add(location=(0, -4, 0), rotation=(pi / 2, 0, 0))
    camera = bpy.context.object
    camera.data.sensor_fit = 'VERTICAL'
    camera.data.sensor_height = 24
    camera.data.lens = 12 / tan(pi / 8)
    scene = bpy.context.scene
    scene.camera = camera
    scene.render.engine = 'CYCLES'
    scene.render.resolution_percentage = 100
    scene.render.resolution_x, scene.render.resolution_y = 160, 90
    scene.render.film_transparent = False
    scene.cycles.device = 'CPU'
    scene.cycles.samples = 512
    scene.cycles.seed = 417
    scene.cycles.use_adaptive_sampling = False
    scene.cycles.use_denoising = False
    scene.cycles.max_bounces = 8
    scene.cycles.diffuse_bounces = 8
    scene.cycles.glossy_bounces = 8
    scene.render.image_settings.file_format = 'OPEN_EXR'
    scene.render.image_settings.color_depth = '32'
    scene.render.filepath = str(folder / 'studio.exr')
    bpy.ops.render.render(write_still=True)
    image = bpy.data.images.load(scene.render.filepath)
    rgba = tuple(image.pixels)
    # Render Result and EXR images start at the bottom. D3D12 starts at the top.
    with (folder / "studio.f32").open("wb") as channels:
        for y in reversed(range(90)):
            for x in range(160):
                i = 4 * (160 * y + x)
                channels.write(pack("<3f", *rgba[i:i + 3]))
    image.file_format = 'PNG'
    image.filepath_raw = str(folder / "studio.png")
    image.save()


if __name__ == "__main__":
    output = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
    output.mkdir()
    studio(output)
    photograph(output)
