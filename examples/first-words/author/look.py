# SPDX-License-Identifier: MIT
# Takes small pictures of the speaker, to judge her shape keys and clips. One lamp stands at the side, so shape shows.
#
#   blender -b --factory-startup -t 4 -P look.py -- plain.glb FOLDER SHOT...
#
# A shot is name/view/angle/shapes/clip@seconds, the last two may stay away: smile/face/45/mouthSmileLeft=.7+jawOpen=.2/Walk@0.4
import json
import math
import os
import struct
import sys

import bpy
import numpy as np
from mathutils import Matrix, Vector

model, folder, *shots = sys.argv[sys.argv.index("--") + 1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=os.path.abspath(model))
scene, meshes = bpy.context.scene, [o for o in bpy.data.objects if o.type == "MESH" and o.parent]
for o in [o for o in bpy.data.objects if o.type == "MESH" and not o.parent]:
    bpy.data.objects.remove(o)


# Blender works out new normals for a moved shape. The game adds the ones in the file, so the pictures do too.
def morphs(path):
    data = open(path, "rb").read()
    size = struct.unpack("<I", data[12:16])[0]
    g, raw = json.loads(data[20:20 + size]), memoryview(data)[28 + size:]
    kinds, wide = {5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}, {"SCALAR": 1, "VEC3": 3}

    def view(v, start, kind, count, n):
        v, kind = g["bufferViews"][v], np.dtype(kinds[kind])
        return np.ndarray((count, n), kind, raw, v.get("byteOffset", 0) + start, (v.get("byteStride", kind.itemsize * n), kind.itemsize)).copy()

    def read(i):
        a, n = g["accessors"][i], wide[g["accessors"][i]["type"]]
        out = view(a["bufferView"], a.get("byteOffset", 0), a["componentType"], a["count"], n) if "bufferView" in a else np.zeros((a["count"], n), np.float32)
        if "sparse" in a:
            s, i_, v_ = a["sparse"], a["sparse"]["indices"], a["sparse"]["values"]
            out[view(i_["bufferView"], i_.get("byteOffset", 0), i_["componentType"], s["count"], 1)[:, 0]] = view(v_["bufferView"], v_.get("byteOffset", 0), a["componentType"], s["count"], n)
        return out @ np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], np.float32)  # Blender's axes.

    out = {}
    for m in g["meshes"]:
        p, names = m["primitives"][0], m.get("extras", {}).get("targetNames", [])
        out[m["name"]] = read(p["attributes"]["POSITION"]), read(p["attributes"]["NORMAL"]), {n: (read(t["POSITION"]), read(t["NORMAL"])) for n, t in zip(names, p.get("targets", []))}
    return out


moves = morphs(os.path.abspath(model))
for o in meshes:
    o.shape_key_clear()
    assert len(o.data.vertices) == len(moves[o.data.name][0]), o.name
rig = next(o for o in bpy.data.objects if o.type == "ARMATURE")
for m in bpy.data.materials:
    shader = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None) if m.node_tree else None
    if not shader:
        continue
    if m.name in ("face", "lids", "limb", "mouth", "tongue"):
        shader.inputs["Subsurface Weight"].default_value = .6
        shader.inputs["Subsurface Radius"].default_value = (1.1, .4, .2)
        shader.inputs["Subsurface Scale"].default_value = .0025
        shader.inputs["Coat Weight"].default_value, shader.inputs["Coat Roughness"].default_value = .1, .34
    if m.name == "hair":
        shader.inputs["Anisotropic"].default_value = .6
scene.render.engine = os.environ.get("ENGINE", "CYCLES")
if scene.render.engine == "CYCLES":
    scene.cycles.device, scene.cycles.samples, scene.cycles.use_denoising = "CPU", int(os.environ.get("SAMPLES", 14)), True
    scene.cycles.transparent_max_bounces = 24
scene.render.threads_mode, scene.render.threads = "FIXED", 4
scene.view_settings.view_transform = "AgX"
world = bpy.data.worlds.new("w")
scene.world = world
world.use_nodes = True
world.node_tree.nodes["Background"].inputs[0].default_value = (.50, .56, .64, 1)
world.node_tree.nodes["Background"].inputs[1].default_value = .42
camera = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
scene.collection.objects.link(camera)
scene.camera = camera


def lamp(name, power, size):
    data = bpy.data.lights.new(name, "AREA")
    data.energy, data.size = power, size
    o = bpy.data.objects.new(name, data)
    scene.collection.objects.link(o)
    return o


key, back = lamp("key", 1, .3), lamp("back", 1, .4)
# view: (joint, moved up and forward, height of the picture in metres, width over height, lens)
VIEWS = {"face": ("head", .035, .07, .30, .82, 85), "mouth": ("head", -.035, .10, .085, 1.35, 100), "eyes": ("head", .035, .10, .075, 2.0, 100),
         "eye": ("eye.L", 0, 0, .042, 1.5, 100), "head": ("head", .02, .02, .46, .8, 85), "tail": ("head", -.08, -.04, .62, .8, 85), "bust": ("upperChest", .12, 0, .75, .8, 85),
         "body": ("hips", -.09, 0, 1.85, .5, 60), "hand": ("hand.L", -.06, 0, .24, 1, 85), "feet": ("foot.L", 0, 0, .5, 1.4, 60)}
HIGH = int(os.environ.get("HIGH", 440))
rest = {n: rig.matrix_world @ rig.data.bones[n].head_local for n in {v[0] for v in VIEWS.values()}}
for shot in shots:
    name, view, angle, *more = shot.split("/")
    shapes = {k: float(v) for k, v in (x.split("=") for x in more[0].split("+") if x)} if more else {}
    for o in meshes:
        p, n, keys = moves[o.data.name]
        for k in set(keys) & set(shapes):
            p, n = p + shapes[k] * keys[k][0], n + shapes[k] * keys[k][1]
        o.data.vertices.foreach_set("co", p.ravel())
        o.data.normals_split_custom_set_from_vertices((n / np.linalg.norm(n, axis=1, keepdims=True)).tolist())
        o.data.update()
    if len(more) > 1 and more[1]:
        clip, seconds = more[1].split("@")
        action = bpy.data.actions[clip]
        rig.animation_data_create().action = action
        rig.animation_data.action_slot = action.slots[0]
        f = float(seconds) * scene.render.fps
        scene.frame_set(int(f), subframe=f % 1)
    else:
        if rig.animation_data:
            rig.animation_data.action = None
        for bone in rig.pose.bones:
            bone.matrix_basis = Matrix()
    joint, up, forward, high, wide, lens = VIEWS[view]
    a = math.radians(float(angle))
    middle = rest[joint] + Vector((0, -forward, up))
    if view != "body" and len(more) > 1:
        bpy.context.view_layer.update()
        middle += (rig.matrix_world @ rig.pose.bones[joint].head) - rest[joint]
    away = high * lens / 24
    camera.data.lens, camera.data.sensor_fit, camera.data.sensor_height, camera.data.sensor_width = lens, "VERTICAL", 24, 36
    camera.data.clip_start = .01
    face = lambda o, at, to: (setattr(o, "location", at), setattr(o, "rotation_euler", (to - at).to_track_quat("-Z", "Y").to_euler()))
    face(camera, middle + Vector((math.sin(a), -math.cos(a), .04)) * away, middle)
    reach = max(high, .3)
    face(key, middle + Vector((-1.35, -1.25, .75)).normalized() * reach * 2.4, middle)
    face(back, middle + Vector((1.2, 1.3, .9)).normalized() * reach * 2.6, middle)
    key.data.energy, back.data.energy = 48 * reach ** 2 * 2.4, 18 * reach ** 2 * 2.6
    key.data.size, back.data.size = reach * .5, reach * .7
    scene.render.resolution_y, scene.render.resolution_x = HIGH, int(HIGH * wide)
    scene.render.filepath = os.path.abspath(os.path.join(folder, name + ".png"))
    bpy.ops.render.render(write_still=True)
