# Blender: cut a single-piece fish model (Tripo) into a body and a tail so the game can beat the tail.
# Finds the fish's long axis, picks the tail end (the end whose cross-section narrows to a thin stalk before the fin),
# and cuts at the stalk. Both pieces keep the original coordinates, so they line up; the game reads the joint off
# the tail piece's bounds.
#   blender -b -P blender_split_fish_tail.py -- <in.fbx> <body_out.fbx> <tail_out.fbx>
import sys
import bpy, bmesh
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=argv[0])
o = [x for x in bpy.context.scene.objects if x.type == "MESH"][0]
bpy.context.view_layer.objects.active = o
o.select_set(True)
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
me = o.data
co = np.empty(len(me.vertices) * 3, dtype=np.float32); me.vertices.foreach_get("co", co); co = co.reshape(-1, 3)
mn, mx = co.min(0), co.max(0)
ax = int(np.argmax(mx - mn))
others = [a for a in range(3) if a != ax]
side = others[int(np.argmin([(mx - mn)[a] for a in others]))]   # the thin axis (left-right)
up = [a for a in others if a != side][0]
L = mx[ax] - mn[ax]
t = (co[:, ax] - mn[ax]) / L
# height profile (fin tips make the tail end TALL but THIN side to side): use side-to-side thickness
bins = 40
thick = np.zeros(bins)
for b in range(bins):
    m = (t >= b / bins) & (t < (b + 1) / bins)
    thick[b] = (co[m, side].max() - co[m, side].min()) if m.any() else 0
print("PROFILE", " ".join("%.3f" % v for v in thick))
# the tail end is the end whose last third is thinner on average
lo_end, hi_end = thick[: bins // 3].mean(), thick[-bins // 3:].mean()
tail_hi = hi_end < lo_end
# stalk = the thinnest bin in the 55%..88% stretch towards the tail
rng = range(int(bins * 0.55), int(bins * 0.88)) if tail_hi else range(int(bins * 0.12), int(bins * 0.45))
stalk = min(rng, key=lambda b: thick[b])
cut = (stalk + 0.5) / bins
print("TAIL at", "max" if tail_hi else "min", "end of axis", ax, "cut at", round(cut, 3))
tail_v = (t > cut) if tail_hi else (t < cut)

ls = np.empty(len(me.polygons), dtype=np.int32); lt = np.empty(len(me.polygons), dtype=np.int32)
me.polygons.foreach_get("loop_start", ls); me.polygons.foreach_get("loop_total", lt)
lv = np.empty(len(me.loops), dtype=np.int32); me.loops.foreach_get("vertex_index", lv)
cs = np.concatenate(([0], np.cumsum(tail_v[lv].astype(np.int32))))
tail_f = (cs[ls + lt] - cs[ls]) * 2 > lt          # most of the face's corners lie in the tail

def export_part(keep_mask, path):
    bpy.ops.object.select_all(action="DESELECT")
    c = o.copy(); c.data = o.data.copy(); bpy.context.scene.collection.objects.link(c)
    bpy.context.view_layer.objects.active = c; c.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT"); bpy.ops.mesh.select_all(action="DESELECT"); bpy.ops.object.mode_set(mode="OBJECT")
    c.data.polygons.foreach_set("select", ~keep_mask)
    bpy.ops.object.mode_set(mode="EDIT"); bpy.ops.mesh.select_mode(type="FACE"); bpy.ops.mesh.delete(type="FACE"); bpy.ops.object.mode_set(mode="OBJECT")
    bpy.ops.export_scene.fbx(filepath=path, use_selection=True, path_mode="STRIP", mesh_smooth_type="FACE")
    print("PART", path, len(c.data.polygons))
    bpy.data.objects.remove(c)

export_part(~tail_f, argv[1])
export_part(tail_f, argv[2])
