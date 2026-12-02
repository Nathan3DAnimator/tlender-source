# Opens a .blend written by Tlender (tlender_tests cenas with TLENDER_CENAS_KEEP=1) in Blender and lists its scenes, view
# layers and the layer collections' flags: blender -b <file> --python tools/blend_cenas_check.py
import bpy

def walk(lc, depth, out):
    for c in lc.children:
        out.append("%s%s exclude=%d holdout=%d indirect=%d hide=%d" % ("  " * depth, c.name, c.exclude, c.holdout, c.indirect_only, c.hide_viewport))
        walk(c, depth + 1, out)

print("CENAS_ATIVA", bpy.context.window.scene.name if bpy.context.window else bpy.context.scene.name)
for sc in bpy.data.scenes:
    objs = sorted(o.name for o in sc.objects)
    print("CENA", sc.name, "res", sc.render.resolution_x, "objetos", objs, "mundo", sc.world.name if sc.world else None)
    for vl in sc.view_layers:
        out = []
        walk(vl.layer_collection, 1, out)
        print("  CAMADA", vl.name, "use", vl.use, "bases", len(vl.objects))
        for line in out:
            print("   ", line)
