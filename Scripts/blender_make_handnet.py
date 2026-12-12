# Blender (headless): the diver's hand net - a brass hoop, a wooden handle with a grip, and a real netting bag
# (knotted diamond mesh you can see through). Points along +X: grip at 0, hoop mouth at ~0.95 m.
#   blender -b -P blender_make_handnet.py -- <out_dir>
# Slots: Wood, Brass, Grip, Net
import sys, os, math
import bpy, bmesh
from mathutils import Vector, Matrix

OUT = sys.argv[sys.argv.index("--") + 1]
os.makedirs(OUT, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene

def mat(name, col, rough=0.5, metal=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*col, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    return m

M = {"Wood": mat("Wood", (0.35, 0.2, 0.1), 0.55), "Brass": mat("Brass", (0.85, 0.6, 0.25), 0.25, 1.0),
     "Grip": mat("Grip", (0.05, 0.05, 0.06), 0.8), "Net": mat("Net", (0.85, 0.82, 0.7), 0.7)}
PARTS = []

def obj(name, bm, m):
    me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
    o = bpy.data.objects.new(name, me); sc.collection.objects.link(o)
    o.data.materials.append(M[m]); PARTS.append(o)
    return o

def tube(name, pts, r, m, segs=8):
    """a round strand through the points"""
    bm = bmesh.new()
    rings = []
    for i, p in enumerate(pts):
        p = Vector(p)
        d = (Vector(pts[min(i + 1, len(pts) - 1)]) - Vector(pts[max(i - 1, 0)])).normalized()
        a = d.orthogonal().normalized(); b = d.cross(a).normalized()
        rings.append([bm.verts.new(p + (a * math.cos(2 * math.pi * k / segs) + b * math.sin(2 * math.pi * k / segs)) * r) for k in range(segs)])
    for i in range(len(rings) - 1):
        for k in range(segs):
            bm.faces.new([rings[i][k], rings[i][(k + 1) % segs], rings[i + 1][(k + 1) % segs], rings[i + 1][k]])
    return obj(name, bm, m)

def cyl(name, r, x0, x1, m, segs=20):
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=r, radius2=r, depth=x1 - x0)
    bmesh.ops.rotate(bm, verts=bm.verts, cent=(0, 0, 0), matrix=Matrix.Rotation(math.radians(90), 3, "Y"))
    bmesh.ops.translate(bm, vec=((x0 + x1) / 2, 0, 0), verts=bm.verts)
    return obj(name, bm, m)

# handle + grip + ferrule
cyl("Handle", 0.016, 0.0, 0.62, "Wood")
cyl("Grip", 0.021, 0.0, 0.2, "Grip")
cyl("Ferrule", 0.022, 0.6, 0.66, "Brass")
cyl("Cap", 0.023, -0.015, 0.005, "Brass")
# hoop: a brass ring standing across the handle's line, mouth facing +X
R, HX = 0.24, 0.9
hoop = [(HX, R * math.cos(2 * math.pi * k / 48), R * math.sin(2 * math.pi * k / 48)) for k in range(49)]
tube("Hoop", hoop, 0.011, "Brass", 10)
tube("Neck", [(0.64, 0, 0), (0.75, 0, -0.08), (HX, 0, -R)], 0.012, "Brass", 10)
# netting bag behind the mouth (towards +X, drooping a little): meridians and rings of thin cord with knots
NM, NR, DEPTH = 20, 7, 0.42
def bag(u, v):
    """u: around (0..1), v: along the bag (0 mouth .. 1 tip)"""
    a = 2 * math.pi * u
    r = R * (1 - v ** 1.6 * 0.82)
    return (HX + DEPTH * v, r * math.cos(a), r * math.sin(a) - 0.09 * v * v)
for k in range(NM):
    # diamond mesh: each strand runs diagonally, half the strands one way, half the other
    for sgn in (1, -1):
        pts = [bag(k / NM + sgn * 0.5 * j / (NR * 2) / NM * 2, j / (NR * 2)) for j in range(NR * 2 + 1)]
        tube("Strand%d_%d" % (k, sgn), pts, 0.0028, "Net", 5)
for j in range(1, NR + 1):
    v = j / (NR + 1)
    tube("Ring%d" % j, [bag(k / 40, v) for k in range(41)], 0.0024, "Net", 5)
# knots where strands cross (small beads)
for k in range(NM):
    for j in range(1, NR * 2, 2):
        bm = bmesh.new(); bmesh.ops.create_icosphere(bm, subdivisions=1, radius=0.0055)
        bmesh.ops.translate(bm, vec=bag((k + 0.5 * (j % 2)) / NM, j / (NR * 2)), verts=bm.verts)
        obj("Knot%d_%d" % (k, j), bm, "Net")

bpy.ops.object.select_all(action="DESELECT")
for p in PARTS: p.select_set(True)
bpy.context.view_layer.objects.active = PARTS[0]
bpy.ops.object.join()
o = bpy.context.view_layer.objects.active
o.name = "SM_HandNet"
bpy.ops.object.shade_smooth()
bpy.ops.export_scene.fbx(filepath=os.path.join(OUT, "SM_HandNet.fbx"), use_selection=True, mesh_smooth_type="FACE", path_mode="STRIP")
print("NET exported", [round(d, 3) for d in o.dimensions], [m.name for m in o.data.materials], len(o.data.polygons))

# preview
try:
    sc.render.engine = "BLENDER_EEVEE"
except TypeError:
    sc.render.engine = "BLENDER_EEVEE_NEXT"
w = bpy.data.worlds.new("W"); sc.world = w; w.use_nodes = True
w.node_tree.nodes["Background"].inputs["Color"].default_value = (0.05, 0.15, 0.25, 1)
cam = bpy.data.objects.new("Cam", bpy.data.cameras.new("Cam")); sc.collection.objects.link(cam); sc.camera = cam
cam.location = (0.8, -1.4, 0.5); cam.rotation_euler = (Vector((0.75, 0, 0)) - cam.location).to_track_quat("-Z", "Y").to_euler()
sun = bpy.data.objects.new("Sun", bpy.data.lights.new("Sun", "SUN")); sun.data.energy = 4; sc.collection.objects.link(sun)
sun.rotation_euler = (math.radians(40), 0, math.radians(30))
sc.render.resolution_x = 900; sc.render.resolution_y = 600
sc.render.filepath = os.path.join(OUT, "preview_net.png")
bpy.ops.render.render(write_still=True)
