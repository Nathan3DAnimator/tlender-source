# Dumps Blender's current theme to Blender's theme XML (the same writer as Preferences > Themes > Export), so the
# Tlender importer can be checked against a real file, and imports a theme XML to print the colors Tlender maps.
#   blender -b --factory-startup --python tools/theme_ref.py -- export <out.xml> [Light]
#   blender -b --factory-startup --python tools/theme_ref.py -- check <in.xml>
import bpy, sys, os
import _rna_xml as rna_xml

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
PATHS = ["user_interface.editor_border", "topbar.space.back", "statusbar.space.back", "view_3d.space.header", "properties.space.back", "user_interface.wcol_menu_back.inner", "properties.space.text", "user_interface.wcol_regular.text_sel", "user_interface.wcol_regular.inner_sel", "user_interface.panel_back", "user_interface.panel_header", "user_interface.panel_sub_back", "regions.sidebars.tab_back", "properties.space.tab_active", "properties.space.tab_inactive", "outliner.selected_highlight", "outliner.active", "user_interface.wcol_regular.inner", "user_interface.wcol_text.inner", "user_interface.wcol_num.inner_sel", "user_interface.icon_object", "user_interface.icon_object_data", "user_interface.icon_collection", "user_interface.icon_shading", "user_interface.icon_modifier", "user_interface.icon_scene", "dopesheet_editor.space.back", "dopesheet_editor.grid", "common.anim.playhead", "common.anim.keyframe", "common.anim.keyframe_selected", "node_editor.space.back", "node_editor.grid", "node_editor.node_backdrop", "node_editor.space.text", "view_3d.space.gradients.high_gradient", "view_3d.space.text", "view_3d.object_selected", "view_3d.object_active", "view_3d.vertex_select", "view_3d.wire_edit", "view_3d.face_select", "view_3d.bone_pose", "view_3d.bone_pose_active"]

def get(theme, path):
    v = theme
    for p in path.split("."):
        v = getattr(v, p)
    return v

def hexc(v):
    return "#" + "".join("%02x" % round(max(0.0, min(1.0, c)) * 255) for c in v)

theme = bpy.context.preferences.themes[0]
if argv and argv[0] == "export":
    if len(argv) > 2 and argv[2] == "Light":
        p = os.path.join(os.path.dirname(bpy.app.binary_path), bpy.app.version_string[:3], "scripts", "presets",
                         "interface_theme", "Blender_Light.xml")
        bpy.ops.script.execute_preset(filepath=p, menu_idname="USERPREF_MT_interface_theme_presets")

    rx = rna_xml
    rx.xml_file_write(bpy.context, argv[1], (("preferences.themes[0]", "Theme"), ("preferences.ui_styles[0]", "ThemeStyle")))
    for path in PATHS:
        try:
            print("REF", path, hexc(get(theme, path)), len(get(theme, path)))
        except AttributeError:
            print("MISSING", path)
elif argv and argv[0] == "check":
    bpy.ops.script.execute_preset(filepath=os.path.abspath(argv[1]), menu_idname="USERPREF_MT_interface_theme_presets")
    for path in PATHS:
        try:
            print("CHK", path, hexc(get(theme, path)))
        except AttributeError:
            print("MISSING", path)
