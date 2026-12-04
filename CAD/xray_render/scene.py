"""Pingu x-ray render: printed shells as clear plastic, the real electronics inside.

    python3 scene.py OUT.png WIDTH HEIGHT SAMPLES [view]

Printed parts: CAD/exports/stl_assembled. Servos, switch, USB socket: the
dummies in CAD/exports/penguin.stp (extracted to mesh/ by step2mesh.py).
Everything else is modelled here at the positions in docs/COMPONENTS.md.
Units: the CAD is in mm; the scene is in metres (S = 0.001).
"""
import math
import os
import sys


import bpy
from mathutils import Matrix, Vector

OUT, RW, RH, SPP = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
VIEW = sys.argv[5] if len(sys.argv) > 5 else "back"
REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
STL = REPO + "/CAD/exports/stl_assembled"
HERE = os.path.dirname(os.path.abspath(__file__))
S = 0.001

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene

# ---------------------------------------------------------------- materials
def mat(name, color, rough=0.4, metal=0.0, coat=0.0, emit=None, emit_strength=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*color, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    b.inputs["Coat Weight"].default_value = coat
    if emit:
        b.inputs["Emission Color"].default_value = (*emit, 1)
        b.inputs["Emission Strength"].default_value = emit_strength
    return m


def ghost(name, tint, edge, alpha_face=0.015, alpha_edge=0.32, coat=0.6, rough=0.03):
    """Clear plastic, x-ray style: nearly invisible face-on, bright at grazing
    angles, with a glossy skin so the shape still reads."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    lw = nt.nodes.new("ShaderNodeLayerWeight")
    lw.inputs["Blend"].default_value = 0.2
    ramp = nt.nodes.new("ShaderNodeMapRange")
    ramp.inputs["To Min"].default_value = alpha_face
    ramp.inputs["To Max"].default_value = alpha_edge
    nt.links.new(lw.outputs["Facing"], ramp.inputs["Value"])
    transp = nt.nodes.new("ShaderNodeBsdfTransparent")
    transp.inputs["Color"].default_value = (*tint, 1)
    gloss = nt.nodes.new("ShaderNodeBsdfPrincipled")
    gloss.inputs["Base Color"].default_value = (*edge, 1)
    gloss.inputs["Roughness"].default_value = rough
    gloss.inputs["Coat Weight"].default_value = coat
    mix = nt.nodes.new("ShaderNodeMixShader")
    nt.links.new(ramp.outputs["Result"], mix.inputs["Fac"])
    nt.links.new(transp.outputs["BSDF"], mix.inputs[1])
    nt.links.new(gloss.outputs["BSDF"], mix.inputs[2])
    nt.links.new(mix.outputs["Shader"], out.inputs["Surface"])
    return m


def textured(name, path, rough=0.5):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes["Principled BSDF"]
    tex = nt.nodes.new("ShaderNodeTexImage")
    tex.image = bpy.data.images.load(path)
    nt.links.new(tex.outputs["Color"], b.inputs["Base Color"])
    b.inputs["Roughness"].default_value = rough
    b.inputs["Coat Weight"].default_value = 0.3
    return m


M = dict(
    shell_white=ghost("shell_white", (0.97, 0.99, 1.0), (0.55, 0.62, 0.70)),
    shell_black=ghost("shell_black", (0.90, 0.93, 0.97), (0.10, 0.12, 0.16), 0.03, 0.45),
    frame=ghost("frame", (0.97, 0.97, 0.97), (0.10, 0.11, 0.12), 0.02, 0.22, coat=0.0, rough=0.5),
    orange=mat("orange", (0.95, 0.38, 0.05), 0.35, coat=0.3),
    servo=mat("servo", (0.035, 0.045, 0.07), 0.45, coat=0.15),
    servo_label=mat("servo_label", (0.75, 0.75, 0.78), 0.5),
    pcb_black=mat("pcb_black", (0.02, 0.02, 0.025), 0.35, coat=0.5),
    pcb_blue=mat("pcb_blue", (0.02, 0.10, 0.45), 0.35, coat=0.5),
    pcb_purple=mat("pcb_purple", (0.18, 0.04, 0.35), 0.35, coat=0.5),
    pcb_green=mat("pcb_green", (0.03, 0.22, 0.10), 0.35, coat=0.5),
    shield=mat("shield", (0.80, 0.80, 0.82), 0.22, metal=1.0),
    gold=mat("gold", (1.0, 0.72, 0.32), 0.25, metal=1.0),
    copper=mat("copper", (0.95, 0.55, 0.30), 0.3, metal=1.0),
    tin=mat("tin", (0.85, 0.86, 0.88), 0.25, metal=1.0),
    plastic_black=mat("plastic_black", (0.015, 0.015, 0.018), 0.45),
    inductor=mat("inductor", (0.08, 0.08, 0.09), 0.6),
    trim_blue=mat("trim_blue", (0.05, 0.25, 0.85), 0.35),
    cap_blue=mat("cap_blue", (0.04, 0.12, 0.45), 0.3, coat=0.6),
    cell=mat("cell", (0.02, 0.32, 0.36), 0.25, coat=0.8),
    cell_b=mat("cell_b", (0.75, 0.08, 0.06), 0.25, coat=0.8),
    cone=mat("cone", (0.12, 0.12, 0.13), 0.7),
    led=mat("led", (0.1, 1.0, 0.4), 0.3, emit=(0.15, 1.0, 0.45), emit_strength=25.0),
    led_red=mat("led_red", (1.0, 0.1, 0.05), 0.3, emit=(1.0, 0.1, 0.05), emit_strength=20.0),
    w_red=mat("w_red", (0.75, 0.04, 0.03), 0.4),
    w_black=mat("w_black", (0.02, 0.02, 0.02), 0.4),
    w_brown=mat("w_brown", (0.28, 0.13, 0.06), 0.4),
    w_orange=mat("w_orange", (1.0, 0.45, 0.05), 0.4),
    w_yellow=mat("w_yellow", (0.95, 0.75, 0.05), 0.4),
    w_blue=mat("w_blue", (0.05, 0.25, 0.9), 0.4),
    w_green=mat("w_green", (0.05, 0.6, 0.2), 0.4),
    w_white=mat("w_white", (0.85, 0.85, 0.85), 0.4),
    perf=textured("perf", os.path.join(HERE, "perfboard.png")),
    floor=mat("floor", (0.003, 0.004, 0.004), 0.55, coat=0.0),
    silk=mat("silk", (0.95, 0.95, 0.95), 0.5),
)


def assign(ob, m):
    ob.data.materials.clear()
    ob.data.materials.append(m)
    return ob


def smooth(ob, angle=35):
    for p in ob.data.polygons:
        p.use_smooth = True
    try:
        ob.data.set_sharp_from_angle(angle=math.radians(angle))
    except Exception:
        pass
    return ob

# ----------------------------------------------------------------- geometry
def box(name, lo, hi, m, bevel=0.0):
    """Axis-aligned box from mm corners."""
    lo, hi = Vector(lo), Vector(hi)
    c = (lo + hi) / 2 * S
    d = (hi - lo) * S
    bpy.ops.mesh.primitive_cube_add(size=1, location=c)
    ob = bpy.context.object
    ob.name = name
    ob.scale = d
    bpy.ops.object.transform_apply(scale=True)
    if bevel:
        mod = ob.modifiers.new("bev", "BEVEL")
        mod.width = bevel * S
        mod.segments = 2
        smooth(ob, 40)
    return assign(ob, m)


def cyl(name, centre, r, length, axis, m, verts=48, bevel=0.0):
    bpy.ops.mesh.primitive_cylinder_add(vertices=verts, radius=r * S, depth=length * S,
                                        location=Vector(centre) * S)
    ob = bpy.context.object
    ob.name = name
    if axis == "X":
        ob.rotation_euler = (0, math.pi / 2, 0)
    elif axis == "Y":
        ob.rotation_euler = (math.pi / 2, 0, 0)
    bpy.ops.object.transform_apply(rotation=True)
    smooth(ob, 30)
    if bevel:
        mod = ob.modifiers.new("bev", "BEVEL")
        mod.width = bevel * S
        mod.segments = 2
    return assign(ob, m)


def stl(path, m, name=None, transform=None):
    bpy.ops.wm.stl_import(filepath=path, global_scale=S)
    ob = bpy.context.object
    ob.name = name or os.path.basename(path)
    if transform:
        ob.matrix_world = transform @ ob.matrix_world
    smooth(ob, 40)
    return assign(ob, m)


def wire(name, pts, m, r=0.5):
    """A cable through mm points, as a smooth bevelled curve."""
    cu = bpy.data.curves.new(name, "CURVE")
    cu.dimensions = "3D"
    cu.bevel_depth = r * S
    cu.bevel_resolution = 3
    sp = cu.splines.new("BEZIER")
    sp.bezier_points.add(len(pts) - 1)
    for bp, p in zip(sp.bezier_points, pts):
        bp.co = Vector(p) * S
        bp.handle_left_type = bp.handle_right_type = "AUTO"
    ob = bpy.data.objects.new(name, cu)
    scene.collection.objects.link(ob)
    ob.data.materials.append(m)
    return ob


def ribbon(name, pts, mats, spread=1.05, along=(1, 0, 0)):
    """A flat multi-core cable (servo lead): parallel wires side by side."""
    a = Vector(along).normalized()
    n = len(mats)
    for k, m in enumerate(mats):
        off = a * ((k - (n - 1) / 2) * spread)
        wire(f"{name}_{k}", [tuple(Vector(p) + off) for p in pts], m, r=0.48)

# =================================================================== printed
flip_rot = Matrix.Translation((0, 0, 78 * S)) @ Matrix.Rotation(math.radians(-90), 4, "X") @ \
    Matrix.Translation((0, 0, -78 * S))   # flippers hanging down, the rest pose
parts = {
    "body_front": M["shell_white"], "body_back": M["shell_black"],
    "head_front": M["shell_white"], "head_back": M["shell_black"],
    "core_frame": M["frame"], "base_plate": M["frame"],
    "leg_L": M["frame"], "leg_R": M["frame"],
    "foot_L": M["orange"], "foot_R": M["orange"],
    "beak_upper": M["orange"], "beak_lower": M["orange"],
    "flipper_L": M["shell_black"], "flipper_R": M["shell_black"],
}
for p, m in parts.items():
    stl(f"{STL}/{p}.stl", m, p, flip_rot if p.startswith("flipper") else None)

# ================================================================ electronics
MESH = os.path.join(HERE, "mesh")
# servos from the STEP: hips 0/1, flippers 2/3, ankles 4/5
for i in range(6):
    stl(f"{MESH}/s{i:03d}.stl", M["servo"], f"servo_{i}")
# the beak servo, low in the skull, shaft along X (a copy of a flipper servo)
beak_tf = Matrix.Translation(((0 - 34.75) * S, 4 * S, (117 - 72.5) * S))
stl(f"{MESH}/s002.stl", M["servo"], "servo_beak", beak_tf)
# back panel: rocker switch and USB-C socket
stl(f"{MESH}/s011.stl", M["plastic_black"], "switch")
stl(f"{MESH}/s012.stl", M["plastic_black"], "usb")
box("rocker", (-26, -43.6, 56), (-16, -42.4, 66), M["w_red"], 0.5)
box("usbc", (22.5, -48.1, 60.5), (31.5, -47.2, 64), M["tin"], 0.8)

# --- battery holder, two 18650s along X
box("holder_base", (-38.5, -26.5, 24), (38.5, 14.5, 26), M["plastic_black"], 0.6)
for x in (-38.5, 36.5):
    box(f"holder_end{x}", (x, -26.5, 26), (x + 2, 14.5, 44), M["plastic_black"], 0.4)
box("holder_mid", (-36.5, -6.9, 26), (36.5, -5.1, 33), M["plastic_black"], 0.3)
for k, (y, m) in enumerate(((-16.0, M["cell"]), (4.0, M["cell_b"]))):
    cyl(f"cell_{k}", (0, y, 35), 9.0, 65, "X", m, 64, 0.6)
    cyl(f"cell_cap_{k}", (33.2 if k == 0 else -33.2, y, 35), 3.5, 1.2, "X", M["tin"], 32)
    cyl(f"cell_ring_{k}", (32.4 if k == 0 else -32.4, y, 35), 8.6, 0.8, "X", M["tin"], 64)
    cyl(f"spring_{k}", (-35.2 if k == 0 else 35.2, y, 35), 4.0, 2.0, "X", M["tin"], 24)

# --- buck converter: board at the front, parts facing back
box("buck_pcb", (-15, 26.4, 25), (15, 28, 47), M["pcb_blue"], 0.3)
box("buck_ind", (-9, 20.4, 28), (3, 26.4, 40), M["inductor"], 1.2)
cyl("buck_ind_top", (-3, 20.3, 34), 4.2, 0.4, "Y", M["copper"], 32)
box("buck_trim", (5, 22.4, 39), (13, 26.4, 45), M["trim_blue"], 0.4)
cyl("buck_screw", (9, 22.2, 42), 1.6, 0.6, "Y", M["gold"], 24)
for x in (6.5, 11.5):
    cyl(f"buck_cap_{x}", (x, 21.4, 31), 2.5, 10, "Y", M["cap_blue"], 32, 0.3)
box("buck_ic", (-12, 25.4, 42), (-6, 26.4, 46), M["plastic_black"])
box("buck_led", (-13.5, 25.6, 27), (-12, 26.4, 28.4), M["led_red"])

# --- protoboard, vertical at the front of the frame
bpy.ops.mesh.primitive_plane_add(size=1)
pb = bpy.context.object
pb.name = "protoboard"
pb.scale = (60 * S, 40 * S, 1)
pb.rotation_euler = (math.pi / 2, 0, 0)
pb.location = (0, 23.4 * S, 65 * S)
bpy.ops.object.transform_apply(location=False, rotation=True, scale=True)
sol = pb.modifiers.new("thick", "SOLIDIFY")
sol.thickness = 1.6 * S
sol.offset = -1
assign(pb, M["perf"])

# --- ESP32-S3-DevKitC-1, standing on female headers, module facing back
box("esp_pcb", (-27.5, 13.3, 52), (27.5, 14.9, 78), M["pcb_black"], 0.4)
box("esp_antenna", (-27.5, 12.5, 57), (-21.0, 13.3, 73), M["pcb_black"])
for z in (59, 62, 65, 68, 71):                       # antenna meander
    box(f"esp_ant_{z}", (-26.5, 12.45, z), (-22.0, 12.5, z + 0.6), M["gold"])
box("esp_shield", (-21.0, 10.4, 57), (-2.0, 13.3, 73), M["shield"], 0.25)
box("esp_usb1", (21.5, 10.6, 55), (27.8, 13.3, 63.5), M["tin"], 0.6)
box("esp_usb2", (21.5, 10.6, 66.5), (27.8, 13.3, 75), M["tin"], 0.6)
box("esp_ldo", (6, 12.2, 60), (10, 13.3, 64), M["plastic_black"])
box("esp_btn1", (13, 11.8, 56), (17, 13.3, 59.5), M["tin"], 0.3)
box("esp_btn2", (13, 11.8, 70.5), (17, 13.3, 74), M["tin"], 0.3)
cyl("esp_btn1c", (15, 11.6, 57.75), 1.0, 0.6, "Y", M["plastic_black"], 16)
cyl("esp_btn2c", (15, 11.6, 72.25), 1.0, 0.6, "Y", M["plastic_black"], 16)
box("esp_led", (2, 12.6, 66), (4, 13.3, 68), M["led"])
for zz in (53.2, 76.8):                               # two rows of header pins
    box(f"hdr_{zz}", (-25.4, 14.9, zz - 1.2), (25.4, 23.4, zz + 1.2), M["plastic_black"], 0.2)
    for k in range(20):
        x = -24.13 + k * 2.54
        box(f"pin_{zz}_{k}", (x - 0.32, 12.2, zz - 0.32), (x + 0.32, 13.3, zz + 0.32), M["gold"])
        cyl(f"sold_{zz}_{k}", (x, 13.1, zz), 0.9, 0.5, "Y", M["tin"], 12)
# silkscreen on the shield
bpy.ops.object.text_add(location=(-11.5 * S, 10.35 * S, 66.5 * S), rotation=(math.pi / 2, 0, 0))
t = bpy.context.object
t.data.body = "ESP32-S3-WROOM-1"
t.data.size = 2.0 * S
t.data.align_x = "CENTER"
t.data.extrude = 0.02 * S
assign(t, M["plastic_black"])
bpy.ops.object.text_add(location=(-11.5 * S, 10.35 * S, 62.5 * S), rotation=(math.pi / 2, 0, 0))
t = bpy.context.object
t.data.body = "N8R8"
t.data.size = 1.8 * S
t.data.align_x = "CENTER"
t.data.extrude = 0.02 * S
assign(t, M["plastic_black"])

# --- servo headers along the bottom of the protoboard (7 x 3 pins)
for k in range(7):
    x = -22 + k * 7.3
    box(f"sh_{k}", (x - 1.3, 19.0, 45.6), (x + 1.3, 23.4, 49.4), M["plastic_black"], 0.2)
    for j in range(3):
        box(f"shp_{k}_{j}", (x - 0.3, 17.4, 46.0 + j * 1.27), (x + 0.3, 19.0, 46.6 + j * 1.27), M["gold"])

# --- front of the protoboard: amp, IMU, bulk capacitor, fuse
box("amp_pcb", (6, 25, 57), (22, 26.6, 70), M["pcb_purple"], 0.3)
box("amp_ic", (11.5, 26.6, 61.5), (15.5, 27.6, 65.5), M["plastic_black"])
box("amp_term", (7, 26.6, 66.5), (13, 32.0, 69.5), M["trim_blue"], 0.3)
box("imu_pcb", (-24, 25, 56), (-3, 26.6, 72), M["pcb_blue"], 0.3)
box("imu_ic", (-15.5, 26.6, 62), (-11.5, 27.5, 66), M["plastic_black"])
cyl("bulk_cap", (-14, 31.0, 79.5), 4.0, 9, "Y", M["cap_blue"], 32, 0.4)
box("fuse", (24, 25, 48), (29, 29, 60), M["plastic_black"], 0.4)

# --- head: speaker firing backwards, mic under the crown
cyl("spk_frame", (0, -21.5, 135), 11.5, 3.0, "Y", M["plastic_black"], 64, 0.3)
cyl("spk_cone", (0, -23.2, 135), 9.5, 0.6, "Y", M["cone"], 64)
cyl("spk_dome", (0, -23.7, 135), 3.0, 0.8, "Y", M["shield"], 32)
cyl("spk_magnet", (0, -18.0, 135), 6.5, 4.0, "Y", M["shield"], 48, 0.4)
box("mic_pcb", (-7.5, -6.5, 154.4), (7.5, 6.5, 156.0), M["pcb_purple"], 0.3)
box("mic_can", (-1.8, -1.5, 156.0), (1.8, 1.5, 157.0), M["shield"], 0.2)
for k in range(6):
    box(f"mic_pin_{k}", (-6.4 + k * 2.54, -6.2, 152.2), (-5.9 + k * 2.54, -5.7, 154.4), M["gold"])

# ===================================================================== wiring
SERVO_LEAD = [M["w_brown"], M["w_red"], M["w_orange"]]
def to_header(k):
    return (-22 + k * 7.3, 17.0, 47.6)
ribbon("lead_hipR", [(21, 2, 14), (16, 0, 24), (6, 4, 30), (-6, 15, 44), to_header(2)], SERVO_LEAD, along=(0, 0, 1))
ribbon("lead_hipL", [(-21, 2, 14), (-16, 0, 24), (-14, 6, 34), (-12, 14, 44), to_header(3)], SERVO_LEAD, along=(0, 0, 1))
ribbon("lead_ankR", [(22, -2, -18), (24, 2, -6), (18, 6, 10), (12, 12, 30), (8, 16, 44), to_header(4)], SERVO_LEAD, along=(0, 0, 1))
ribbon("lead_ankL", [(-22, -2, -18), (-24, 2, -6), (-18, 6, 10), (-20, 12, 30), (-18, 16, 44), to_header(1)], SERVO_LEAD, along=(0, 0, 1))
ribbon("lead_flipR", [(30, 2, 60), (28, 8, 52), (20, 14, 46), to_header(5)], SERVO_LEAD, along=(0, 0, 1))
ribbon("lead_flipL", [(-30, 2, 60), (-28, 8, 52), (-24, 14, 46), to_header(0)], SERVO_LEAD, along=(0, 0, 1))
ribbon("lead_beak", [(0, 2, 102), (4, 6, 92), (14, 14, 70), (24, 16, 54), to_header(6)], SERVO_LEAD, along=(1, 0, 0))
# battery -> fuse -> switch -> buck, and the buck's 6 V out to the servo rail
wire("bat_pos", [(37, 4, 40), (40, -8, 50), (36, -26, 60), (-10, -30, 62), (-18, -30, 62)], M["w_red"], 0.65)
wire("bat_neg", [(-37, 4, 40), (-38, 10, 44), (-20, 16, 40), (-12, 20, 36)], M["w_black"], 0.65)
wire("sw_buck", [(-20, -12, 60), (-24, 0, 50), (-16, 12, 40), (-11, 21, 36)], M["w_red"], 0.6)
wire("buck_rail", [(10, 20, 44), (16, 18, 46), (24, 17, 47.5)], M["w_red"], 0.55)
wire("vin", [(-4, 20, 44), (-8, 18, 49), (-14, 14.9, 52)], M["w_orange"], 0.45)
# speaker and mic down the neck to the amp / ESP32
wire("spk_a", [(0, -15, 132), (2, -6, 118), (6, 6, 100), (12, 20, 84), (14, 25.5, 70)], M["w_red"], 0.4)
wire("spk_b", [(1.2, -15, 132), (3.2, -6, 118), (7.2, 6, 100), (13.2, 20, 84), (15.4, 25.5, 70)], M["w_black"], 0.4)
for k, m in enumerate((M["w_white"], M["w_yellow"], M["w_green"], M["w_blue"])):
    o = (k - 1.5) * 1.0
    wire(f"mic_{k}", [(-5 + o, -6, 152), (-6 + o, -4, 130), (-8 + o, 4, 104), (-12 + o, 10, 84), (-14 + o, 12.5, 77)], m, 0.35)
# usb to esp
wire("usb_lead", [(25, -30, 62), (28, -10, 64), (30, 6, 60), (27.5, 11.5, 59)], M["w_black"], 0.9)

# ================================================================= the stage
bpy.ops.mesh.primitive_plane_add(size=4, location=(0, 0, -64 * S))
assign(bpy.context.object, M["floor"])

world = bpy.data.worlds.new("w")
scene.world = world
world.use_nodes = True
bg = world.node_tree.nodes["Background"]
bg.inputs["Color"].default_value = (0.006, 0.010, 0.009, 1)
bg.inputs["Strength"].default_value = 1.0


def area(name, loc, look, size, power, color):
    ld = bpy.data.lights.new(name, "AREA")
    ld.size = size
    ld.energy = power
    ld.color = color
    ob = bpy.data.objects.new(name, ld)
    scene.collection.objects.link(ob)
    ob.location = loc
    d = Vector(look) - Vector(loc)
    ob.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
    return ob

target = (0, 0, 0.055)
area("key", (-0.35, -0.45, 0.55), target, 0.35, 16, (1.0, 0.96, 0.9))
area("fill", (0.5, -0.2, 0.15), target, 0.6, 3, (0.85, 0.92, 1.0))
area("rim_cool", (0.25, 0.45, 0.35), target, 0.2, 22, (0.45, 0.7, 1.0))
area("rim_warm", (-0.4, 0.35, 0.05), target, 0.2, 14, (1.0, 0.62, 0.3))
area("top", (0, 0, 0.6), target, 0.3, 4, (1, 1, 1))

cam_d = bpy.data.cameras.new("cam")
cam_d.lens = 85
cam = bpy.data.objects.new("cam", cam_d)
scene.collection.objects.link(cam)
scene.camera = cam
views = {
    "back": (-0.22, -0.45, 0.33),     # rear three-quarter: battery, ESP32, speaker
    "front": (0.33, 0.45, 0.17),      # front three-quarter: face, buck, amp, IMU
    "side": (-0.75, -0.05, 0.18),
}
cam.location = views[VIEW]
look = Vector((0, 0, 0.054)) if VIEW != "back" else Vector((0, 0, 0.058))
cam.rotation_euler = (look - cam.location).to_track_quat("-Z", "Y").to_euler()
cam_d.dof.use_dof = True
cam_d.dof.focus_distance = (look - cam.location).length
cam_d.dof.aperture_fstop = 8.0

r = scene.render
r.engine = "CYCLES"
r.resolution_x, r.resolution_y = RW, RH
r.film_transparent = False
scene.cycles.device = "CPU"
scene.cycles.samples = SPP
scene.cycles.use_denoising = True
scene.cycles.denoiser = "OPENIMAGEDENOISE"
scene.cycles.denoising_prefilter = "ACCURATE"
scene.cycles.denoising_quality = "HIGH"
scene.cycles.max_bounces = 10
scene.cycles.transparent_max_bounces = 24
scene.cycles.transmission_bounces = 6
scene.cycles.caustics_reflective = False
scene.cycles.caustics_refractive = False
scene.view_settings.view_transform = "AgX"
scene.view_settings.look = "AgX - Medium High Contrast"
r.image_settings.file_format = "PNG"
r.filepath = OUT
bpy.ops.render.render(write_still=True)
print("rendered", OUT)
