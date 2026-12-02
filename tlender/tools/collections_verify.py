# Opens a .blend the Tlender exporter wrote for the collection test (tests/test_collections.c, test_collections_blend,
# kept with TLENDER_COLL_KEEP=1) and checks what Blender sees: the tree, the collections' flags, color tags and instance
# offsets, the view layer's Exclude and eye, the objects' links and visibility, the instancing empty.
#   blender -b <file.blend> --python tools/collections_verify.py
# Prints "OK" or the differences and exits with 1.
import sys

import bpy

errors = []


def check(cond, what):
    if not cond:
        errors.append(what)


sc = bpy.context.scene
vl = bpy.context.view_layer
colls = bpy.data.collections


def parent_of(name):
    def walk(c, parent):
        for ch in c.children:
            if ch.name == name:
                return parent
            r = walk(ch, ch.name)
            if r:
                return r
        return None

    return walk(sc.collection, "Scene Collection")


def layer(name):
    def walk(lc):
        if lc.collection.name == name:
            return lc
        for ch in lc.children:
            r = walk(ch)
            if r:
                return r
        return None

    return walk(vl.layer_collection)


for name in ("Collection", "Pedras", "Luzes", "Sub"):
    check(name in colls, "coleção %s existe" % name)
if not errors:
    check(parent_of("Collection") == "Scene Collection", "Collection na Scene Collection")
    check(parent_of("Pedras") == "Collection", "Pedras dentro de Collection (%s)" % parent_of("Pedras"))
    check(parent_of("Luzes") == "Scene Collection", "Luzes na Scene Collection")
    check(parent_of("Sub") == "Luzes", "Sub dentro de Luzes")
    p = colls["Pedras"]
    check(p.color_tag == "COLOR_05", "cor de Pedras (%s)" % p.color_tag)
    check(p.hide_render, "Pedras fora do render")
    check(tuple(round(v, 4) for v in p.instance_offset) == (0.5, 0.0, -1.0), "deslocamento de Pedras %s" % (tuple(p.instance_offset),))
    check(layer("Pedras").exclude, "Pedras excluída da camada")
    check(layer("Luzes").hide_viewport, "Luzes oculta (olho)")
    check(colls["Luzes"].hide_select, "Luzes não selecionável")
    check(colls["Sub"].hide_viewport, "Sub desligada nas viewports")
    cube = bpy.data.objects["Cube"]
    check(set(c.name for c in cube.users_collection) == {"Collection", "Pedras"}, "Cube em Collection e Pedras")
    light = bpy.data.objects["Light"]
    check([c.name for c in light.users_collection] == ["Sub"], "Light só em Sub")
    check(cube.visible_get() and bpy.data.objects["Camera"].visible_get() and not light.visible_get(),
          "visibilidade: Cube %s Camera %s Light %s" % (cube.visible_get(), bpy.data.objects["Camera"].visible_get(), light.visible_get()))
    empties = [o for o in bpy.data.objects if o.type == "EMPTY"]
    check(len(empties) == 1 and empties[0].instance_type == "COLLECTION" and empties[0].instance_collection == p,
          "o empty instancia Pedras")
    # the evaluated instances: the cube at the empty, moved by the offset
    deps = bpy.context.evaluated_depsgraph_get()
    inst = [i.matrix_world.copy() for i in deps.object_instances if i.is_instance and i.object.name.startswith("Cube")]
    check(len(inst) == 1, "uma instância avaliada do cubo (%d)" % len(inst))
    if inst:
        m = inst[0]
        e = empties[0].matrix_world
        want = e.translation + e.to_3x3() @ (cube.matrix_world.translation - p.instance_offset)
        check((m.translation - want).length < 1e-4, "posição da instância %s (esperado %s)" % (tuple(m.translation), tuple(want)))

print("%s: %s" % (bpy.data.filepath, "OK" if not errors else "; ".join(errors)))
sys.exit(1 if errors else 0)
