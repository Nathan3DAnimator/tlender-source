# Node Wrangler's Principled Texture Setup name matching, as the add-on does it (the reference for
# tests/test_nodes.c). Run: blender -b --factory-startup --python tools/nw_match_ref.py
# Prints, for each file set, the file chosen for each socket (in the add-on's socket order) as C initializers.
import addon_utils

addon_utils.enable("node_wrangler", default_set=True)
from node_wrangler.utils.paths import match_files_to_socket_names  # noqa: E402

TAGS = [
    ("Displacement", "displacement displace disp dsp height heightmap"),
    ("Base Color", "diffuse diff albedo base col color basecolor"),
    ("Metallic", "metallic metalness metal mtl"),
    ("Specular IOR Level", "specularity specular spec spc"),
    ("Roughness", "roughness rough rgh gloss glossy glossiness"),
    ("Bump", "bump bmp"),
    ("Normal", "normal nor nrm nrml norm"),
    ("Transmission Weight", "transmission transparency"),
    ("Emission Color", "emission emissive emit"),
    ("Alpha", "alpha opacity"),
    ("Ambient Occlusion", "ao ambient occlusion"),
]

SETS = [
    ["Bricks054_2K-PNG_Color.png", "Bricks054_2K-PNG_Roughness.png", "Bricks054_2K-PNG_NormalGL.png",
     "Bricks054_2K-PNG_NormalDX.png", "Bricks054_2K-PNG_Displacement.png", "Bricks054_2K-PNG_AmbientOcclusion.png"],
    ["WallTexture_diff_2k.002.jpg", "WallTexture_rough_2k.002.jpg", "WallTexture_nor_gl_2k.002.jpg",
     "WallTexture_metal_2k.002.jpg", "WallTexture_bump_2k.002.jpg"],
    ["rock_albedo.png", "rock_gloss.png", "rock_height.png", "rock_spec.png", "rock_emission.png", "rock_opacity.png"],
    ["MetalPlates_BaseColor.jpg", "MetalPlates_Metalness.jpg", "MetalPlates_Roughness.jpg", "MetalPlates_Normal.jpg"],
    ["a.png", "b_color.png"],
    ["texture.png"],
]


class F:
    def __init__(self, name):
        self.name = name


for files in SETS:
    sockets = [[name, tags.split(" "), None] for name, tags in TAGS]
    match_files_to_socket_names([F(n) for n in files], sockets)
    picks = [files.index(s[2]) if s[2] else -1 for s in sockets]
    print("NWREF {", ", ".join(str(p) for p in picks), "}")
