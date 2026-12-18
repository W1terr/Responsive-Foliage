"""Responsive Foliage animation export: writes the armature's animation straight to a Skyrim SE .hkx
(branches.hkx for tree branches, made with the LEFT arm up - the game mirrors it for branches on your right -
or plants.hkx for bushes; no converter needed).

The clip plays while you walk through tall bushes and tree branches with your weapon sheathed. It is a LAYER: the game
keeps animating your walk or run, and for every upper body bone (spine, neck, head, shoulders, arms, hands, fingers) the
plugin adds the turn from the clip's FIRST frame (the standing pose) to the clip's pose. The legs are never taken.

  frame 0                 the standing pose everything is measured from: leave it as it is
  LoopStart .. LoopEnd    plays over and over while you are in the bushes (make LoopEnd look like LoopStart)
  the frames around them  only for you to see it come in and go out (the game fades the layer in and out)

The armature is the one io_hkx_animation imports (bones named and posed like the game's skeleton, 1 Blender unit =
10 game units)."""

bl_info = {
    "name": "Responsive Foliage Animation Export",
    "author": "W1ter",
    "version": (1, 0, 0),
    "blender": (4, 2, 0),
    "location": "3D View > Sidebar (N) > Responsive Foliage",
    "description": "Export the walk-through-bushes layer as a .hkx for Responsive Foliage",
    "category": "Animation",
}

import math
import os

import bpy
import mathutils
import numpy as np

from . import forearm_twist, hkx_write
from .skeleton_data import BONES

TEMPLATE = os.path.join(os.path.dirname(__file__), "template.hkx")
MARKERS = (("LoopStart", "the loop starts"), ("LoopEnd", "the loop ends (looks like LoopStart)"))


def find_armature(context):
    obj = context.view_layer.objects.active
    if obj and obj.type == "ARMATURE":
        return obj
    return next((o for o in context.scene.objects if o.type == "ARMATURE"), None)


def length_scale(armature):
    try:
        return float(armature.data.iohkx.length_scale) or 10.0
    except AttributeError:
        return 10.0


def markers(context, armature):
    """(frame, name) of the timeline markers, else of the action's pose markers"""
    found = [(m.frame, m.name) for m in context.scene.timeline_markers]
    if not found and armature.animation_data and armature.animation_data.action:
        found = [(m.frame, m.name) for m in armature.animation_data.action.pose_markers]
    return sorted(found)


def sample(context, armature, scale, frames_wanted=None):
    """per frame, per skeleton bone: (translation, quaternion xyzw) relative to the parent bone, in game units"""
    scene = context.scene
    names = [b[0] for b in BONES]
    frames = []
    current = scene.frame_current
    wanted = frames_wanted or range(scene.frame_start, scene.frame_end + 1)
    try:
        for frame in wanted:
            scene.frame_set(frame)
            model = []
            keys = []
            for i, (name, parent, ref_t, ref_q) in enumerate(BONES):
                pbone = armature.pose.bones.get(name)
                if pbone:
                    loc, rot, _ = pbone.matrix.decompose()
                    m = (mathutils.Vector(loc) * scale, rot.to_matrix())
                else:
                    # a bone the armature doesn't have: its reference pose under its parent
                    r = mathutils.Quaternion((ref_q[3], ref_q[0], ref_q[1], ref_q[2])).to_matrix()
                    t = mathutils.Vector(ref_t)
                    if parent >= 0:
                        pt, pr = model[parent]
                        m = (pt + pr @ t, pr @ r)
                    else:
                        m = (t, r)
                model.append(m)
                t, r = m
                if parent >= 0:
                    pt, pr = model[parent]
                    inv = pr.transposed()
                    t, r = inv @ (t - pt), inv @ r
                q = r.to_quaternion()
                keys.append(((t.x, t.y, t.z), (q.x, q.y, q.z, q.w)))
            frames.append(keys)
    finally:
        scene.frame_set(current)
    tracks = []
    for i in range(len(names)):
        tracks.append((np.array([f[i][0] for f in frames]), np.array([f[i][1] for f in frames])))
    return tracks, len(frames)


def seam(context, armature, a, b):
    """how far (degrees, the worst bone) frame b is from frame a"""
    tracks, _ = sample(context, armature, length_scale(armature), (a, b))
    worst = 0.0
    for _, quats in tracks:
        d = abs(float(np.dot(quats[0], quats[1])))
        worst = max(worst, math.degrees(2.0 * math.acos(min(1.0, d))))
    return worst


class RFANIM_OT_export(bpy.types.Operator):
    """Write the animation to the output path as a Skyrim SE .hkx"""

    bl_idname = "rf_anim.export"
    bl_label = "Export .hkx"

    def execute(self, context):
        scene = context.scene
        armature = find_armature(context)
        if not armature:
            self.report({"ERROR"}, "No armature in the scene")
            return {"CANCELLED"}
        frames = scene.frame_end - scene.frame_start + 1
        if frames < 3 or frames > 256:
            self.report({"ERROR"}, "The scene needs 3 to 256 frames (start and end frame)")
            return {"CANCELLED"}
        missing = [b[0] for b in BONES if b[0] not in armature.pose.bones]
        path = bpy.path.abspath(scene.rf_anim_output)
        if not path.lower().endswith(".hkx"):
            self.report({"ERROR"}, "The output path must end in .hkx")
            return {"CANCELLED"}
        fps = scene.render.fps / scene.render.fps_base
        tracks, count = sample(context, armature, length_scale(armature))
        forearm_twist.follow(tracks, BONES)  # the wrists turn with the hands (no candy wrapper)
        duration = (count - 1) / fps
        found = markers(context, armature)
        notes = [((frame - scene.frame_start) / fps, name) for frame, name in found if scene.frame_start <= frame <= scene.frame_end]
        os.makedirs(os.path.dirname(path), exist_ok=True)
        size = hkx_write.write(path, TEMPLATE, duration, count, tracks, notes)
        names = ", ".join(f"{n} {t:.2f} s" for t, n in notes) or "no markers"
        text = f"Exported {count} frames ({duration:.2f} s), {names} -> {path} ({size // 1024} KB)"
        if missing:
            text += f". {len(missing)} bones not in the armature kept their rest pose"
        frame_of = {n.lower(): f for f, n in found}
        if "loopstart" not in frame_of or "loopend" not in frame_of:
            text += ". No LoopStart / LoopEnd marker: the whole clip loops"
        elif frame_of["loopend"] > frame_of["loopstart"]:
            jump = seam(context, armature, frame_of["loopstart"], frame_of["loopend"])
            if jump > 1.0:
                text += f". LoopEnd is {jump:.0f} deg off LoopStart: the loop may jump"
        scene.rf_anim_last = text
        self.report({"INFO"}, text)
        return {"FINISHED"}


class RFANIM_OT_end_like_start(bpy.types.Operator):
    """Key every bone on the LoopEnd frame with the LoopStart frame's pose, so the loop goes round without a jump"""

    bl_idname = "rf_anim.end_like_start"
    bl_label = "LoopEnd = LoopStart"
    bl_options = {"REGISTER", "UNDO"}

    def execute(self, context):
        scene = context.scene
        armature = find_armature(context)
        if not armature:
            self.report({"ERROR"}, "No armature in the scene")
            return {"CANCELLED"}
        frame_of = {n.lower(): f for f, n in markers(context, armature)}
        if "loopstart" not in frame_of or "loopend" not in frame_of:
            self.report({"ERROR"}, "Set the LoopStart and LoopEnd markers first")
            return {"CANCELLED"}
        start, end = frame_of["loopstart"], frame_of["loopend"]
        current = scene.frame_current
        scene.frame_set(start)
        pose = {b.name: (b.location.copy(), b.rotation_quaternion.copy(), b.rotation_euler.copy(), b.scale.copy())
                for b in armature.pose.bones}
        scene.frame_set(end)
        for b in armature.pose.bones:
            loc, quat, euler, scale = pose[b.name]
            b.location, b.scale = loc, scale
            if b.rotation_mode == "QUATERNION":
                b.rotation_quaternion = quat
                b.keyframe_insert("rotation_quaternion", frame=end)
            else:
                b.rotation_euler = euler
                b.keyframe_insert("rotation_euler", frame=end)
            b.keyframe_insert("location", frame=end)
        scene.frame_set(current)
        self.report({"INFO"}, f"Frame {end} keyed with frame {start}'s pose")
        return {"FINISHED"}


class RFANIM_OT_open_output(bpy.types.Operator):
    """Open the folder the animation is exported to"""

    bl_idname = "rf_anim.open_output"
    bl_label = "Open output folder"

    def execute(self, context):
        folder = os.path.dirname(bpy.path.abspath(context.scene.rf_anim_output))
        os.makedirs(folder, exist_ok=True)
        os.startfile(folder)
        return {"FINISHED"}


class RFANIM_OT_add_marker(bpy.types.Operator):
    """Put a timing marker on the current frame (moves it if it exists)"""

    bl_idname = "rf_anim.add_marker"
    bl_label = "Marker"

    name: bpy.props.StringProperty()

    def execute(self, context):
        scene = context.scene
        marker = scene.timeline_markers.get(self.name) or scene.timeline_markers.new(self.name)
        marker.frame = scene.frame_current
        return {"FINISHED"}


class RFANIM_PT_panel(bpy.types.Panel):
    bl_label = "Responsive Foliage"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "Responsive Foliage"

    def draw(self, context):
        scene = context.scene
        layout = self.layout
        armature = find_armature(context)
        col = layout.column(align=True)
        col.label(text=f"Armature: {armature.name if armature else 'none'}")
        fps = scene.render.fps / scene.render.fps_base
        count = scene.frame_end - scene.frame_start + 1
        col.label(text=f"Frames {scene.frame_start}-{scene.frame_end} ({(count - 1) / fps:.2f} s)")
        col.label(text="First frame = standing (the layer's zero)")
        col.label(text="Only the upper body is used in the game")
        layout.separator()
        box = layout.box()
        box.label(text="Markers")
        found = dict((n.lower(), f) for f, n in (markers(context, armature) if armature else []))
        for name, what in MARKERS:
            row = box.row()
            frame = found.get(name.lower())
            row.label(text=f"{name}: {frame if frame is not None else '-'}  ({what})")
            op = row.operator("rf_anim.add_marker", text="Set here")
            op.name = name
        box.operator("rf_anim.end_like_start", icon="FILE_REFRESH")
        layout.separator()
        layout.prop(scene, "rf_anim_output", text="Output")
        layout.operator("rf_anim.export", icon="EXPORT")
        layout.operator("rf_anim.open_output", icon="FILE_FOLDER")
        if scene.rf_anim_last:
            for line in scene.rf_anim_last.split(". "):
                layout.label(text=line)
        layout.separator()
        layout.label(text="Copy Output\\Meshes into the mod's Data folder;")
        layout.label(text="the game reads it at start: restart Skyrim to see it")


classes = (RFANIM_OT_export, RFANIM_OT_end_like_start, RFANIM_OT_open_output, RFANIM_OT_add_marker, RFANIM_PT_panel)


def register():
    bpy.types.Scene.rf_anim_output = bpy.props.StringProperty(
        name="Output", subtype="FILE_PATH", default="//Output/Meshes/ResponsiveFoliage/Animations/branches.hkx",
        options={"PATH_SUPPORTS_BLEND_RELATIVE"},
        description="Where the clip is written (the game loads Data\\Meshes\\ResponsiveFoliage\\Animations\\branches.hkx and plants.hkx)")
    bpy.types.Scene.rf_anim_last = bpy.props.StringProperty(default="")
    for cls in classes:
        bpy.utils.register_class(cls)


def unregister():
    for cls in reversed(classes):
        bpy.utils.unregister_class(cls)
    del bpy.types.Scene.rf_anim_output
    del bpy.types.Scene.rf_anim_last
