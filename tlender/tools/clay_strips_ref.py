# The direction and the profile of Blender's Clay Strips (and Clay / Draw) on a flat grid: a stroke along X with the
# brush radius locked in the scene (0.3 m), the mean height change and the heights across and along the stroke. The
# test tests/test_sculpt.c (sculpt direction) checks Tlender against these numbers. Needs the UI (the stroke operator
# crashes in background mode: no undo stack), so it opens a window for a few seconds and quits:
#   blender --factory-startup --python tools/clay_strips_ref.py -- <saÃ­da.txt>
import bpy, sys
from mathutils import Vector
from bpy_extras.view3d_utils import location_3d_to_region_2d

out = sys.argv[sys.argv.index('--') + 1] if '--' in sys.argv else None
lines = []
N = 96

def height_at(ob, x, y):
    # the grid's vertex nearest to (x, y)
    i = round((x + 1.0) / 2.0 * N)
    j = round((y + 1.0) / 2.0 * N)
    return ob.data.vertices[j * (N + 1) + i].co.z

def run(brush_name, invert):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=N, y_subdivisions=N, size=2.0)
    ob = bpy.context.active_object
    before = [v.co.z for v in ob.data.vertices]
    win = bpy.context.window_manager.windows[0]
    area = [a for a in win.screen.areas if a.type == 'VIEW_3D'][0]
    region = [r for r in area.regions if r.type == 'WINDOW'][0]
    rv3d = area.spaces.active.region_3d
    with bpy.context.temp_override(window=win, area=area, region=region):
        bpy.ops.object.mode_set(mode='SCULPT')
        bpy.ops.brush.asset_activate(asset_library_type='ESSENTIALS',
                                     relative_asset_identifier='brushes/essentials_brushes-mesh_sculpt.blend/Brush/' + brush_name)
        ts = bpy.context.tool_settings
        sd = ts.sculpt
        sd.use_symmetry_x = False
        ups = getattr(sd, 'unified_paint_settings', None) or getattr(ts, 'unified_paint_settings', None)
        if ups: ups.use_unified_size = False
        br = sd.brush
        br.use_locked_size = 'SCENE'
        br.unprojected_size = 0.6  # 5.x: the diameter (radius 0.3)
        pts = []
        for i in range(12):
            loc = Vector((-0.3 + 0.05 * i, 0.0, 0.0))
            m = location_3d_to_region_2d(region, rv3d, loc)
            pts.append({"name": "", "location": loc, "mouse": m, "mouse_event": m, "pressure": 1.0, "size": 60.0,
                        "time": float(i), "is_start": i == 0, "x_tilt": 0.0, "y_tilt": 0.0})
        bpy.ops.sculpt.brush_stroke(stroke=pts, mode='INVERT' if invert else 'NORMAL')
        bpy.ops.object.mode_set(mode='OBJECT')
    after = [v.co.z for v in ob.data.vertices]
    d = [a - b for a, b in zip(after, before)]
    moved = [x for x in d if abs(x) > 1e-6]
    mean = sum(moved) / len(moved) if moved else 0.0
    across = ' '.join('%.4f' % height_at(ob, 0.0, -0.4 + 0.05 * k) for k in range(17))
    along = ' '.join('%.4f' % height_at(ob, -0.6 + 0.05 * k, 0.0) for k in range(25))
    lines.append('%s invert=%d moved=%d mean_dz=%.5f max=%.5f min=%.5f' % (brush_name, invert, len(moved), mean, max(d), min(d)))
    lines.append('  across(x=0, y=-0.4..0.4) %s' % across)
    lines.append('  along(y=0, x=-0.6..0.6) %s' % along)

def main():
    for name in ['Clay Strips', 'Clay', 'Draw']:
        for inv in (False, True):
            try:
                run(name, inv)
            except Exception as e:
                lines.append('ERR %s %d %s' % (name, inv, e))
    txt = '\n'.join(lines) + '\n'
    print(txt)
    if out:
        open(out, 'w').write(txt)
    bpy.ops.wm.quit_blender()

bpy.app.timers.register(main, first_interval=1.5)
