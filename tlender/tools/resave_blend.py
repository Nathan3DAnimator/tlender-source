# Opens a .blend and saves a copy with this Blender (its versioning applied), gzip-compressed. Used to make the 2.8x
# test files from the 2.79 ones (tests/data/blend/v279 -> v280, v283, v293):
#
#   blender28x -b <in.blend> --python tools/resave_blend.py -- <out.blend>
#
# Then the reference of the copy: tools/gen_blend_import_tests.py -- --dump <out.blend> <out.json> in Blender 4.5.
import os
import sys

import bpy

argv = sys.argv[sys.argv.index("--") + 1:]
out = os.path.abspath(argv[0])
os.makedirs(os.path.dirname(out), exist_ok=True)
prefs = getattr(bpy.context, "preferences", None) or bpy.context.user_preferences
prefs.filepaths.save_version = 0
bpy.ops.wm.save_as_mainfile(filepath=out, compress=True, copy=True, relative_remap=True)
print("salvo:", out, os.path.getsize(out), "bytes")
