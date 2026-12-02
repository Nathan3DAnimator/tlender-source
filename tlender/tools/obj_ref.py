# Reference files of Tlender's OBJ/PLY/STL tests (tests/test_io_obj.c), made by Blender's own exporters and dumped by
# its own importers.
#
#   blender -b --factory-startup --python tools/obj_ref.py -- [<out_dir>]
#   blender -b --factory-startup --python tools/obj_ref.py -- --dump <file> <file.json> [--split-groups] [--merge]
#
# Writes into <out_dir> (default tests/data/obj):
#   blender_scene.obj/.mtl       cube, smooth UV sphere with a metallic material, monkey with a textured material
#                                (map_Kd + normal map) and a second slot, an n-gon cylinder (Blender's defaults)
#   blender_pbr.obj/.mtl         the same with the PBR extension (Pr/Pm/Ps/Pc...)
#   blender_scene.ply            binary little endian, with normals and colors; blender_ascii.ply the same in ASCII
#   blender_scene.stl            binary (80 zero bytes of header); blender_ascii.stl
#   edge_be.ply                  big endian, int8/uint16/double properties, uint16 counts, int indices, an edge element
#   solid_binary.stl             a binary STL whose header starts with "solid"
# and next to every reference file (and the hand-written edge.obj / edge_ascii.ply / ...) a .json with what Blender's
# importer makes of it: objects (transform), meshes (vertices, faces, UVs, smooth, material of each face, loose edges)
# and materials (Principled BSDF values and the textures feeding it).
import json
import math
import os
import struct
import sys

import bpy

V = bpy.app.version


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    for coll in (bpy.data.meshes, bpy.data.materials, bpy.data.images):
        for d in list(coll):
            coll.remove(d)


# ---------------------------------------------------------------------------
# Dump of an import
# ---------------------------------------------------------------------------

def principled_of(mat):
    if not mat or not mat.use_nodes:
        return None
    for n in mat.node_tree.nodes:
        if n.type == "BSDF_PRINCIPLED":
            return n
    return None


def trace_texture(sock):
    """The image feeding a socket: directly, through Separate Color, or through a Normal Map node."""
    if not sock.is_linked:
        return None
    link = sock.links[0]
    node, out = link.from_node, link.from_socket.name
    info = {}
    if node.type == "NORMAL_MAP":
        info["normal_strength"] = r6(node.inputs["Strength"].default_value)
        if not node.inputs["Color"].is_linked:
            return info
        link = node.inputs["Color"].links[0]
        node, out = link.from_node, link.from_socket.name
    if node.type in ("SEPARATE_COLOR", "SEPRGB"):
        info["channel"] = out
        link = node.inputs[0].links[0]
        node, out = link.from_node, link.from_socket.name
    if node.type != "TEX_IMAGE":
        info["node"] = node.type
        return info
    info["output"] = out
    info["path"] = os.path.basename(bpy.path.abspath(node.image.filepath)) if node.image else ""
    info["colorspace"] = node.image.colorspace_settings.name if node.image else ""
    info["interpolation"] = node.interpolation
    info["extension"] = node.extension
    info["projection"] = node.projection
    vin = node.inputs["Vector"]
    if vin.is_linked:
        m = vin.links[0].from_node
        if m.type == "MAPPING":
            info["mapping"] = {"location": vec(m.inputs["Location"].default_value),
                               "rotation": vec(m.inputs["Rotation"].default_value),
                               "scale": vec(m.inputs["Scale"].default_value)}
    return info


INPUTS = ["Base Color", "Metallic", "Roughness", "IOR", "Alpha", "Specular IOR Level", "Emission Color",
          "Emission Strength", "Transmission Weight", "Coat Weight", "Coat Roughness", "Sheen Weight", "Anisotropic",
          "Anisotropic Rotation", "Normal"]


def dump_material(mat):
    d = {"name": mat.name}
    b = principled_of(mat)
    if not b:
        d["diffuse_color"] = vec(mat.diffuse_color)
        return d
    vals, texs = {}, {}
    for name in INPUTS:
        s = b.inputs.get(name)
        if s is None:
            continue
        if hasattr(s, "default_value") and name != "Normal":
            v = s.default_value
            vals[name] = vec(v) if hasattr(v, "__len__") else r6(v)
        t = trace_texture(s)
        if t is not None:
            texs[name] = t
    d["inputs"] = vals
    d["textures"] = texs
    d["blend_method"] = getattr(mat, "blend_method", "")
    return d


def shading(me):
    """Per face: the corner normals Blender shows differ from the face normal (the face looks smooth)."""
    cn = getattr(me, "corner_normals", None)
    if cn is None or len(cn) != len(me.loops):
        me.calc_normals_split()
        normals = [l.normal for l in me.loops]
    else:
        normals = [c.vector for c in cn]
    return [any(normals[l].dot(p.normal) < 0.9999 for l in p.loop_indices) for p in me.polygons]


def dump_object(o):
    d = {"name": o.name, "type": o.type, "location": vec(o.location), "rotation": vec(o.rotation_euler),
         "scale": vec(o.scale)}
    if o.type == "MESH":
        me = o.data
        uv = me.uv_layers.active
        face_edges = set()
        for p in me.polygons:
            face_edges.update(p.edge_keys)
        d["mesh"] = {
            "name": me.name,
            "verts": [r6(c) for v in me.vertices for c in v.co],
            "faces": [list(p.vertices) for p in me.polygons],
            "uv": [r6(c) for l in uv.data for c in l.uv] if uv else None,
            "smooth": [p.use_smooth for p in me.polygons],
            "shading": shading(me),
            "mat": [p.material_index for p in me.polygons],
            "materials": [m.name if m else "" for m in me.materials],
            "edges": len(me.edges),
            "loose_edges": sum(1 for e in me.edges if e.key not in face_edges),
            "custom_normals": bool(getattr(me, "has_custom_normals", False)),
            "colors": len(me.color_attributes),
            "attributes": sorted(a.name for a in me.attributes if not a.name.startswith(".")),
        }
    return d


def import_file(path, split_groups=False, merge=False):
    ext = os.path.splitext(path)[1].lower()
    if ext == ".obj":
        bpy.ops.wm.obj_import(filepath=path, use_split_groups=split_groups)
    elif ext == ".ply":
        bpy.ops.wm.ply_import(filepath=path, merge_verts=merge)
    elif ext == ".stl":
        bpy.ops.wm.stl_import(filepath=path)


def dump(path, jpath, split_groups=False, merge=False):
    clear()
    import_file(path, split_groups, merge)
    objs = sorted(bpy.data.objects, key=lambda o: o.name)
    mats = sorted(bpy.data.materials, key=lambda m: m.name)
    data = {"blender": list(V), "file": os.path.basename(path), "objects": [dump_object(o) for o in objs],
            "materials": [dump_material(m) for m in mats]}
    with open(jpath, "w", encoding="utf-8") as f:
        json.dump(data, f, separators=(",", ":"), ensure_ascii=False)
    print("dumped", path, "->", jpath, len(objs), "objects")


# ---------------------------------------------------------------------------
# Reference scene exported by Blender
# ---------------------------------------------------------------------------

def build_scene(tex_path):
    clear()
    bpy.ops.mesh.primitive_cube_add(location=(0, 0, 0))
    cube = bpy.context.object
    m0 = bpy.data.materials.new("Plain")
    cube.data.materials.append(m0)

    bpy.ops.mesh.primitive_uv_sphere_add(segments=12, ring_count=6, location=(3, 0, 0))
    bpy.ops.object.shade_smooth()
    sph = bpy.context.object
    m1 = bpy.data.materials.new("Metal")
    m1.use_nodes = True
    b = principled_of(m1)
    b.inputs["Base Color"].default_value = (0.8, 0.1, 0.1, 1)
    b.inputs["Metallic"].default_value = 0.7
    b.inputs["Roughness"].default_value = 0.2
    b.inputs["Emission Color"].default_value = (0.1, 0.2, 0.3, 1)
    b.inputs["Emission Strength"].default_value = 2.0
    sph.data.materials.append(m1)
    sph.rotation_euler = (0.3, 0.2, 0.1)
    sph.scale = (1, 1.5, 1)

    bpy.ops.mesh.primitive_monkey_add(location=(-3, 0, 0))
    bpy.ops.object.shade_smooth()
    mk = bpy.context.object
    m2 = bpy.data.materials.new("Textured")
    m2.use_nodes = True
    nt = m2.node_tree
    b = principled_of(m2)
    img = bpy.data.images.load(tex_path)
    t = nt.nodes.new("ShaderNodeTexImage")
    t.image = img
    nt.links.new(t.outputs["Color"], b.inputs["Base Color"])
    t2 = nt.nodes.new("ShaderNodeTexImage")
    t2.image = img
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.inputs["Strength"].default_value = 0.5
    nt.links.new(t2.outputs["Color"], nm.inputs["Color"])
    nt.links.new(nm.outputs["Normal"], b.inputs["Normal"])
    b.inputs["Alpha"].default_value = 0.6
    mk.data.materials.append(m2)
    mk.data.materials.append(m0)
    for p in mk.data.polygons:
        p.material_index = 1 if p.center.z > 0.3 else 0

    bpy.ops.mesh.primitive_cylinder_add(vertices=7, location=(0, 4, 0), end_fill_type="NGON")
    cyl = bpy.context.object
    m3 = bpy.data.materials.new("Glass")
    m3.use_nodes = True
    b = principled_of(m3)
    b.inputs["Transmission Weight"].default_value = 1.0
    b.inputs["IOR"].default_value = 1.45
    b.inputs["Roughness"].default_value = 0.05
    cyl.data.materials.append(m3)
    # Colors for PLY
    for o in (cube, sph, mk, cyl):
        ca = o.data.color_attributes.new("Col", "BYTE_COLOR", "POINT")
        for i, c in enumerate(ca.data):
            c.color = ((i * 37 % 255) / 255.0, (i * 91 % 255) / 255.0, (i * 13 % 255) / 255.0, 1.0)


def write_binary_edge_files(out):
    # PLY, big endian: double x/y/z, int8 nx (scaled, unknown to Blender: an attribute), uint16 s/t-less, uchar
    # colors, a face list with ushort counts and int indices, an edge element
    verts = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (0.5, 0.5, 1)]
    faces = [[0, 1, 2, 3], [0, 1, 4], [1, 2, 4], [2, 3, 4], [3, 0, 4]]
    head = ("ply\nformat binary_big_endian 1.0\ncomment Tlender test: big endian\nelement vertex %d\n"
            "property double x\nproperty double y\nproperty double z\nproperty float u\nproperty float v\n"
            "property uchar red\nproperty uchar green\nproperty uchar blue\nproperty short extra\n"
            "element face %d\nproperty list ushort int vertex_indices\nproperty uchar flags\n"
            "element edge 2\nproperty int vertex1\nproperty int vertex2\nend_header\n") % (len(verts), len(faces))
    with open(os.path.join(out, "edge_be.ply"), "wb") as f:
        f.write(head.encode("ascii"))
        for i, v in enumerate(verts):
            f.write(struct.pack(">dddffBBBh", v[0], v[1], v[2], v[0] * 0.5, v[1] * 0.25, 10 * i, 20 * i, 30 * i, -i))
        for fc in faces:
            f.write(struct.pack(">H", len(fc)) + struct.pack(">%di" % len(fc), *fc) + struct.pack(">B", 7))
        f.write(struct.pack(">ii", 0, 2))
        f.write(struct.pack(">ii", 1, 3))
    # Binary STL whose 80-byte header starts with "solid": the size decides
    tris = [((0, 0, 1), (0, 0, 0), (1, 0, 0), (1, 1, 0)), ((0, 0, 1), (0, 0, 0), (1, 1, 0), (0, 1, 0)),
            ((0, 0, -1), (0, 0, 0), (0, 1, 0), (0, 0, 0))]  # the last one is degenerate
    with open(os.path.join(out, "solid_binary.stl"), "wb") as f:
        f.write(b"solid but binary".ljust(80, b" "))
        f.write(struct.pack("<I", len(tris)))
        for t in tris:
            f.write(struct.pack("<12fH", *[c for v in t for c in v], 0))


def generate(out):
    os.makedirs(out, exist_ok=True)
    tex = os.path.join(out, "tex dir", "checker map.png")
    build_scene(tex)
    p = os.path.join(out, "blender_scene.obj")
    bpy.ops.wm.obj_export(filepath=p, path_mode="RELATIVE")
    bpy.ops.wm.obj_export(filepath=os.path.join(out, "blender_pbr.obj"), export_pbr_extensions=True,
                          path_mode="RELATIVE")
    bpy.ops.wm.ply_export(filepath=os.path.join(out, "blender_scene.ply"), export_normals=True)
    bpy.ops.wm.ply_export(filepath=os.path.join(out, "blender_ascii.ply"), export_normals=True, ascii_format=True)
    bpy.ops.wm.stl_export(filepath=os.path.join(out, "blender_scene.stl"))
    bpy.ops.wm.stl_export(filepath=os.path.join(out, "blender_ascii.stl"), ascii_format=True)
    write_binary_edge_files(out)
    for name in sorted(os.listdir(out)):
        base, ext = os.path.splitext(name)
        if ext.lower() not in (".obj", ".ply", ".stl"):
            continue
        dump(os.path.join(out, name), os.path.join(out, base + ext.replace(".", "_") + ".json"))
    dump(os.path.join(out, "edge.obj"), os.path.join(out, "edge_obj_groups.json"), split_groups=True)
    dump(os.path.join(out, "edge_be.ply"), os.path.join(out, "edge_be_ply_merge.json"), merge=True)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if argv and argv[0] == "--dump":
        dump(os.path.abspath(argv[1]), os.path.abspath(argv[2]), "--split-groups" in argv, "--merge" in argv)
        return
    out = argv[0] if argv else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "data", "obj")
    generate(os.path.abspath(out))


main()
