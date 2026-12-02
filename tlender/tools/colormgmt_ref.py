# Reference data for the view transforms (src/colormgmt.c), from Blender's own color management.
#
#   blender -b --factory-startup --python tools/colormgmt_ref.py -- ref tests/data/colormgmt/ref.bin
#       Saves a 64x64 float image of test colors with Image.save_render (16-bit PNG, no dither) through every view
#       transform / look / exposure / gamma below and writes the scene-linear inputs and the display outputs.
#   blender -b --factory-startup --python tools/colormgmt_ref.py -- luts data/colormanagement
#       Packs the LUTs of Blender's OCIO config the view transforms use into colormgmt_luts.bin (embedded by CMake).
#
# ref.bin (little endian): "TLCM", u32 count of colors N, N*3 f32 inputs, u32 config count, then per config:
#   u8 name length + name (view|look|exposure|gamma), N*3 u16 outputs (display-encoded, x65535).
import bpy, os, sys, struct, random, math

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
CM = os.path.join(os.path.dirname(bpy.app.binary_path), "%d.%d" % bpy.app.version[:2], "datafiles", "colormanagement")


def test_colors():
    rnd = random.Random(1234)
    cols = []
    cols.append((0.0, 0.0, 0.0))
    cols.append((-0.01, 0.02, -0.005))
    k = -14.0
    while k <= 14.0 + 1e-6:  # greys
        v = 2.0 ** k
        cols.append((v, v, v))
        k += 0.25
    hues = [(1, 0, 0), (0, 1, 0), (0, 0, 1), (1, 1, 0), (0, 1, 1), (1, 0, 1), (1, 0.5, 0), (0.8, 0.5, 0.35)]
    for h in hues:
        for sat in (1.0, 0.5):
            for i in range(25):
                v = 2.0 ** (-10 + i * 0.9)
                c = tuple(v * (sat * h[j] + (1 - sat)) for j in range(3))
                cols.append(c)
    while len(cols) < 64 * 64:
        lv = rnd.uniform(-12.0, 10.0)
        c = [rnd.random() ** 2 for _ in range(3)]
        m = max(c) or 1.0
        c = [2.0 ** lv * x / m for x in c]
        if rnd.random() < 0.05:
            c[rnd.randrange(3)] = -rnd.random() * 0.02 * 2.0 ** lv
        cols.append(tuple(c))
    return cols[:64 * 64]


CONFIGS = [
    ("Standard", "None", 0.0, 1.0),
    ("Standard", "None", 1.5, 1.0),
    ("Standard", "None", 0.0, 2.2),
    ("Standard", "Medium High Contrast", 0.0, 1.0),
    ("Filmic", "None", 0.0, 1.0),
    ("Filmic", "Very High Contrast", 0.0, 1.0),
    ("Filmic", "High Contrast", 0.0, 1.0),
    ("Filmic", "Medium High Contrast", 0.0, 1.0),
    ("Filmic", "Medium Contrast", 0.0, 1.0),
    ("Filmic", "Medium Low Contrast", 0.0, 1.0),
    ("Filmic", "Low Contrast", 0.0, 1.0),
    ("Filmic", "Very Low Contrast", 0.0, 1.0),
    ("Filmic", "None", -1.0, 0.8),
    ("AgX", "None", 0.0, 1.0),
    ("AgX", "AgX - Punchy", 0.0, 1.0),
    ("AgX", "AgX - Greyscale", 0.0, 1.0),
    ("AgX", "AgX - Very High Contrast", 0.0, 1.0),
    ("AgX", "AgX - High Contrast", 0.0, 1.0),
    ("AgX", "AgX - Medium High Contrast", 0.0, 1.0),
    ("AgX", "AgX - Base Contrast", 0.0, 1.0),
    ("AgX", "AgX - Medium Low Contrast", 0.0, 1.0),
    ("AgX", "AgX - Low Contrast", 0.0, 1.0),
    ("AgX", "AgX - Very Low Contrast", 0.0, 1.0),
    ("AgX", "None", 2.0, 1.4),
    ("AgX", "AgX - Punchy", -1.5, 1.0),
    ("Khronos PBR Neutral", "None", 0.0, 1.0),
    ("Khronos PBR Neutral", "Low Contrast", 0.5, 1.0),
    ("Raw", "None", 0.0, 1.0),
    ("Raw", "None", 1.0, 2.0),
    ("Filmic Log", "None", 0.0, 1.0),
    ("False Color", "None", 0.0, 1.0),
    ("False Color", "False Color - High Contrast", 0.0, 1.0),
    ("ACES 1.3", "None", 0.0, 1.0),
    ("ACES 1.3", "None", 1.5, 1.0),
    ("ACES 2.0", "None", 0.0, 1.0),
    ("ACES 2.0", "None", -2.0, 1.2),
]


def make_ref(out_path):
    cols = test_colors()
    n = len(cols)
    img = bpy.data.images.new("cmref", 64, 64, alpha=True, float_buffer=True)
    img.colorspace_settings.name = "Linear Rec.709"
    px = []
    for c in cols:
        px += [c[0], c[1], c[2], 1.0]
    img.pixels.foreach_set(px)
    s = bpy.context.scene
    s.render.dither_intensity = 0.0
    ims = s.render.image_settings
    ims.file_format = "PNG"
    ims.color_depth = "16"
    ims.color_mode = "RGB"
    ims.compression = 0
    tmp = os.path.join(bpy.app.tempdir or os.environ.get("TEMP", "."), "cmref.png")
    data = bytearray(b"TLCM") + struct.pack("<I", n)
    for c in cols:
        data += struct.pack("<3f", *c)
    data += struct.pack("<I", len(CONFIGS))
    for view, look, exposure, gamma in CONFIGS:
        vs = s.view_settings
        vs.view_transform = view
        vs.look = look
        vs.exposure = exposure
        vs.gamma = gamma
        img.save_render(tmp, scene=s)
        back = bpy.data.images.load(tmp)
        back.colorspace_settings.name = "Non-Color"
        bp = [0.0] * (n * 4)
        back.pixels.foreach_get(bp)
        name = ("%s|%s|%g|%g" % (view, look, exposure, gamma)).encode()
        data += struct.pack("<B", len(name)) + name
        for i in range(n):
            for j in range(3):
                data += struct.pack("<H", int(round(bp[i * 4 + j] * 65535.0)))
        bpy.data.images.remove(back)
        print("ref", view, look, exposure, gamma)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(data)
    print("wrote", out_path, len(data), "bytes")


# --- LUTs -------------------------------------------------------------------------------------------------------------
def read_cube(path):
    size, vals = 0, []
    with open(path) as f:
        for line in f:
            t = line.split()
            if not t or t[0].startswith("#"):
                continue
            if t[0] == "LUT_3D_SIZE":
                size = int(t[1])
            elif t[0][0] in "-0123456789.":
                vals.append((float(t[0]), float(t[1]), float(t[2])))
    assert size and len(vals) == size ** 3, path
    return size, vals


def read_spi1d(path):
    vals, frm, inside, comps = [], (0.0, 1.0), False, 1
    with open(path) as f:
        for line in f:
            t = line.split()
            if not t:
                continue
            if t[0] == "From":
                frm = (float(t[1]), float(t[2]))
            elif t[0] == "Components":
                comps = int(t[1])
            elif t[0] == "{":
                inside = True
            elif t[0] == "}":
                inside = False
            elif inside:
                vals += [float(x) for x in t[:comps]]
    return frm, vals, comps


def punchy_table():
    # The darks of AgX - Punchy (a GradingToneTransform, then a CDL power) sampled from OCIO over the AgX Log values
    # below its start (0.4); above it the look is the CDL power alone (src/colormgmt.c). Per channel, no crosstalk.
    import PyOpenColorIO as O
    cfg = O.GetCurrentConfig()
    p = cfg.getProcessor(cfg.getLook("AgX - Punchy").getTransform()).getDefaultCPUProcessor()
    lo, hi, size = -0.5, 0.4, 2049
    vals = [p.applyRGB([lo + (hi - lo) * i / (size - 1)] * 3)[0] for i in range(size)]
    vmin, vmax = min(vals), max(vals)
    q = [int(round((x - vmin) * 65535.0 / (vmax - vmin))) for x in vals]
    body, prev = bytearray(), 0
    for x in q:
        body += struct.pack("<H", (x - prev) & 0xFFFF)
        prev = x
    name = b"agx_punchy_tone"
    print("lut", name, 1, size, "range", vmin, vmax)
    return struct.pack("<B", len(name)) + name + struct.pack("<BIffff", 1, size, lo, hi, vmin, vmax) + body


ACES_LO, ACES_HI, ACES_SIZE = -12.47393, 12.5260688117, 97


def aces_table(name, view):
    # An ACES view of Blender's config (the OCIO built-in output transform: scene linear to the sRGB display) baked on
    # a lattice over log2 of the scene-linear Rec.709 value (ACES_LO..ACES_HI stops, red fastest), display-encoded.
    import PyOpenColorIO as O
    import numpy as np
    cfg = O.Config.CreateFromFile(os.path.join(CM, "config.ocio"))
    tr = O.DisplayViewTransform(src=O.ROLE_SCENE_LINEAR, display="sRGB", view=view)
    cpu = cfg.getProcessor(tr).getDefaultCPUProcessor()
    n = ACES_SIZE
    axis = np.exp2(ACES_LO + (ACES_HI - ACES_LO) * np.arange(n, dtype=np.float64) / (n - 1)).astype(np.float32)
    grid = np.empty((n, n, n, 3), dtype=np.float32)  # [b][g][r]
    grid[..., 0] = axis[None, None, :]
    grid[..., 1] = axis[None, :, None]
    grid[..., 2] = axis[:, None, None]
    flat = np.ascontiguousarray(grid.reshape(-1, 3))
    cpu.applyRGB(flat)
    vals = [float(x) for x in flat.reshape(-1)]
    # how far the lattice is from the exact transform on the test colors (tetrahedral, as src/colormgmt.c)
    worst = 0.0
    cols = [c for c in test_colors() if min(c) > 2.0 ** ACES_LO]
    exact = np.array(cols, dtype=np.float32)
    cpu.applyRGB(exact)
    lat = flat.reshape(n, n, n, 3)
    for c, ex in zip(cols, exact):
        f = [min(max((math.log2(x) - ACES_LO) / (ACES_HI - ACES_LO), 0.0), 1.0) * (n - 1) for x in c]
        i0 = [min(int(v), n - 2) for v in f]
        d = [f[k] - i0[k] for k in range(3)]
        order = sorted(range(3), key=lambda k: -d[k])
        idx = list(i0)
        acc = lat[idx[2], idx[1], idx[0]] * (1 - d[order[0]])
        for q in range(3):
            idx[order[q]] += 1
            w = d[order[q]] - (d[order[q + 1]] if q < 2 else 0.0)
            acc = acc + lat[idx[2], idx[1], idx[0]] * w
        worst = max(worst, float(np.max(np.abs(acc - ex))))
    print("aces", view, "lattice", n, "worst error on the test colors: %.5f (%.2f levels of 255)" % (worst, worst * 255))
    return name, 3, n, ACES_LO, ACES_HI, vals


def make_luts(out_dir):
    # colormgmt_luts.bin: "TLCL", u32 unpacked length, zlib stream of: u32 table count, then per table: u8 name
    # length + name, u8 kind (3 = 3D cube, 1 = 1D, 2 = 1D RGB), u32 size, f32 domain min/max, f32 value min/max, then the values
    # quantized to u16 over [value min, value max] as deltas per component (3D: size^3 RGB, red fastest; 1D: size; 1D RGB: size RGB).
    tables = [
        ("agx_base_srgb", os.path.join(CM, "luts", "AgX_Base_sRGB.cube"), 3),
        ("agx_base_rec2020", os.path.join(CM, "luts", "AgX_Base_Rec2020.cube"), 3),
        ("agx_false_color", os.path.join(CM, "luts", "AgX_False_Color.spi1d"), 2),
        ("lum_comp_bt2020", os.path.join(CM, "luts", "luminance_compensation_bt2020.cube"), 3),
        ("pbr_neutral", os.path.join(CM, "luts", "pbrNeutral.cube"), 3),
        ("filmic_desat", os.path.join(CM, "filmic", "filmic_desat_33.cube"), 3),
        ("filmic_base", os.path.join(CM, "filmic", "filmic_to_0-70_1-03.spi1d"), 1),
        ("filmic_vhigh", os.path.join(CM, "filmic", "filmic_to_1.20_1-00.spi1d"), 1),
        ("filmic_high", os.path.join(CM, "filmic", "filmic_to_0.99_1-0075.spi1d"), 1),
        ("filmic_mhigh", os.path.join(CM, "filmic", "filmic_to_0-85_1-011.spi1d"), 1),
        ("filmic_mlow", os.path.join(CM, "filmic", "filmic_to_0-60_1-04.spi1d"), 1),
        ("filmic_low", os.path.join(CM, "filmic", "filmic_to_0-48_1-09.spi1d"), 1),
        ("filmic_vlow", os.path.join(CM, "filmic", "filmic_to_0-35_1-30.spi1d"), 1),
    ]
    import zlib
    data = bytearray(struct.pack("<I", len(tables)))
    baked = [aces_table("aces13_srgb", "ACES 1.3"), aces_table("aces20_srgb", "ACES 2.0")]
    for entry in tables + baked:
        if len(entry) == 6:  # baked here: name, kind, size, domain, values
            name, kind, size, lo, hi, flat = entry
        elif entry[2] == 3:
            name, path, kind = entry
            size, vals = read_cube(path)
            flat = [x for v in vals for x in v]
            lo, hi = 0.0, 1.0
        else:
            name, path, kind = entry
            (lo, hi), flat, nc = read_spi1d(path)
            size = len(flat) // nc
        vmin, vmax = min(flat), max(flat)
        scale = 65535.0 / (vmax - vmin) if vmax > vmin else 0.0
        q = [int(round((x - vmin) * scale)) for x in flat]
        # deltas per component (the tables are smooth: deflate packs them far better)
        comps = 1 if kind == 1 else 3
        body = bytearray()
        prev = [0] * comps
        for i, x in enumerate(q):
            c = i % comps
            body += struct.pack("<H", (x - prev[c]) & 0xFFFF)
            prev[c] = x
        data += struct.pack("<B", len(name)) + name.encode() + struct.pack("<BIffff", kind, size, lo, hi, vmin, vmax)
        data += body
        print("lut", name, kind, size, "range", vmin, vmax)
    data[0:4] = struct.pack("<I", len(tables) + len(baked) + 1)
    data += punchy_table()
    os.makedirs(out_dir, exist_ok=True)
    p = os.path.join(out_dir, "colormgmt_luts.bin")
    packed = zlib.compress(bytes(data), 9)
    with open(p, "wb") as f:
        f.write(b"TLCL" + struct.pack("<I", len(data)) + packed)
    print("wrote", p, len(packed) + 8, "bytes (raw", len(data), ")")


if argv and argv[0] == "ref":
    make_ref(argv[1])
elif argv and argv[0] == "luts":
    make_luts(argv[1])
else:
    print(__doc__ if __doc__ else "usage: -- ref <file> | -- luts <dir>")
