# Writes the image files of `tlender_tests imgformats` and their reference pixels.
#   blender -b --factory-startup --python tools/imgformats_ref.py -- tests/data/imgfmt
# The files come from Blender 5.1's own writers (Image.save_render with the scene's file settings), from the
# OpenImageIO that ships with it (the EXR codecs Blender does not offer, tiled and multi-part EXR, float and tiled TIFF,
# ) and from small writers here for the formats nothing in Blender writes (DDS with random
# BC1-BC7 blocks, PSD). Each <file>.ref holds the pixels as OpenImageIO decodes them ("TLIR", w, h, type: 0 = 8-bit
# RGBA, 1 = float RGBA; top row first); Cineon and DPX also get <file>.bref, the pixels Blender itself shows.
import bpy, os, sys, struct, math, random
import OpenImageIO as oiio

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out = os.path.abspath(argv[0] if argv else "tests/data/imgfmt")
os.makedirs(out, exist_ok=True)
W, H = 45, 33


def hsh(x, y, s):
    v = (x * 374761393 + y * 668265263 + s * 2147483647) & 0xFFFFFFFF
    v = ((v ^ (v >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((v ^ (v >> 16)) & 0xFFFF) / 65535.0


def pattern(w, h, hdr=False):
    """RGBA floats, top row first: gradients, a checker, fine waves, a little noise; alpha from 0 to 1."""
    px = []
    for y in range(h):
        for x in range(w):
            u, v = x / (w - 1), y / (h - 1)
            chk = 1.0 if ((x // 6) + (y // 6)) % 2 else 0.0
            r = 0.15 + 0.7 * u
            g = 0.5 + 0.35 * math.sin(x * 0.9) * math.cos(y * 0.7)
            b = 0.25 * chk + 0.6 * v
            n = (hsh(x, y, 1) - 0.5) * 0.06
            rgb = [min(max(c + n, 0.0), 1.0) for c in (r, g, b)]
            if hdr:
                rgb = [c * (1.0 + 7.0 * u * v) for c in rgb]
            a = 1.0 if x < w // 3 else min(max(0.15 + 0.85 * v, 0.0), 1.0)
            if y == 0 and x > w // 2:
                a = 0.0
            px.append(rgb + [a])
    return px


def write_ref(path, suffix="ref", blender_pixels=None):
    """The reference pixels of path, as OpenImageIO decodes them (or blender_pixels)."""
    if blender_pixels is not None:
        w, h, data, is_float = blender_pixels
    else:
        cfg = oiio.ImageSpec()
        cfg.attribute("oiio:UnassociatedAlpha", 1)  # straight alpha, as the files store it
        inp = oiio.ImageInput.open(path, cfg)
        if not inp:
            raise RuntimeError("OIIO não abriu " + path + ": " + oiio.geterror())
        spec = inp.spec()
        w, h, nc = spec.width, spec.height, spec.nchannels
        is_float = spec.format.basetype in (oiio.FLOAT, oiio.HALF, oiio.DOUBLE) or path.endswith((".dpx", ".cin"))
        raw = inp.read_image(0, 0, 0, nc, "float")
        inp.close()
        data = []
        names = list(spec.channelnames)
        ia = spec.alpha_channel
        for y in range(h):
            for x in range(w):
                p = raw[y][x]
                if nc == 1:
                    rgba = [p[0], p[0], p[0], 1.0]
                elif nc == 2:
                    rgba = [p[0], p[0], p[0], p[1]]
                else:
                    rgba = [p[0], p[1], p[2], p[ia] if ia >= 0 else (p[3] if nc >= 4 else 1.0)]
                data.append([float(c) for c in rgba])
    with open(path + "." + suffix, "wb") as f:
        f.write(b"TLIR" + struct.pack("<3i", w, h, 1 if is_float else 0))
        if is_float:
            f.write(struct.pack("<%df" % (w * h * 4), *[c for p in data for c in p]))
        else:
            f.write(bytes(min(max(int(round(c * 255.0)), 0), 255) for p in data for c in p))


def blender_pixels(path):
    img = bpy.data.images.load(path)
    w, h = img.size
    px = [0.0] * (w * h * 4)
    img.pixels.foreach_get(px)
    rows = []
    for y in range(h):
        r = (h - 1 - y) * w * 4
        for x in range(w):
            rows.append(px[r + x * 4:r + x * 4 + 4])
    return w, h, rows, True


if "--refs" in argv:  # only the references of the files already there
    for name in sorted(os.listdir(out)):
        if name.endswith((".ref", ".bref")):
            continue
        p = os.path.join(out, name)
        write_ref(p)
        if name.endswith((".dpx", ".cin", ".hdr")):
            write_ref(p, "bref", blender_pixels(p))
    sys.exit(0)

scene = bpy.context.scene
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.view_settings.exposure = 0.0
scene.view_settings.gamma = 1.0
scene.display_settings.display_device = "sRGB"


def make_image(name, w, h, float_buf, hdr=False):
    img = bpy.data.images.new(name, w, h, alpha=True, float_buffer=float_buf)
    p = pattern(w, h, hdr)
    flat = []
    for y in range(h - 1, -1, -1):  # Blender's rows start at the bottom
        for x in range(w):
            flat.extend(p[y * w + x])
    img.pixels.foreach_set(flat)
    return img


IMG8 = make_image("src8", W, H, False)
IMGF = make_image("srcf", W, H, True, hdr=True)
IMGJ = make_image("srcj", 96, 72, False)


def save(name, img, fmt, **opts):
    s = scene.render.image_settings
    s.file_format = fmt
    for k, v in opts.items():
        setattr(s, k, v)
    path = os.path.join(out, name)
    img.save_render(path, scene=scene)
    write_ref(path)
    print("blender:", name, os.path.getsize(path))
    return path


# --- Blender's writers ---
save("png16_rgba.png", IMG8, "PNG", color_mode="RGBA", color_depth="16", compression=15)
save("tga_rle.tga", IMG8, "TARGA", color_mode="RGBA")
save("tga_raw.tga", IMG8, "TARGA_RAW", color_mode="RGB")
save("bmp_rgb.bmp", IMG8, "BMP", color_mode="RGB")
save("iris_rgba.rgb", IMG8, "IRIS", color_mode="RGBA")
save("iris_bw.rgb", IMG8, "IRIS", color_mode="BW")
for codec in ("NONE", "DEFLATE", "LZW", "PACKBITS"):
    save("tiff8_%s.tif" % codec.lower(), IMG8, "TIFF", color_mode="RGBA", color_depth="8", tiff_codec=codec)
save("tiff16_deflate.tif", IMG8, "TIFF", color_mode="RGB", color_depth="16", tiff_codec="DEFLATE")
for depth in ("8", "10", "12", "16"):
    p = save("dpx%s.dpx" % depth, IMG8, "DPX", color_mode="RGB", color_depth=depth, use_cineon_log=False)
    write_ref(p, "bref", blender_pixels(p))
p = save("cineon.cin", IMG8, "CINEON", color_mode="RGB")
write_ref(p, "bref", blender_pixels(p))
p = save("hdr.hdr", IMGF, "HDR", color_mode="RGB")
write_ref(p, "bref", blender_pixels(p))
save("jp2_q90.jp2", IMGJ, "JPEG2000", color_mode="RGB", color_depth="8", quality=90, jpeg2k_codec="JP2",
     use_jpeg2k_ycc=False)
save("jp2_q100_rgba.jp2", IMGJ, "JPEG2000", color_mode="RGBA", color_depth="8", quality=100, jpeg2k_codec="JP2")
save("j2k_q60.j2k", IMGJ, "JPEG2000", color_mode="RGB", color_depth="8", quality=60, jpeg2k_codec="J2K")
save("jp2_ycc.jp2", IMGJ, "JPEG2000", color_mode="RGB", color_depth="8", quality=85, jpeg2k_codec="JP2",
     use_jpeg2k_ycc=True)
save("jp2_16.jp2", IMGJ, "JPEG2000", color_mode="RGB", color_depth="16", quality=100, jpeg2k_codec="JP2",
     use_jpeg2k_ycc=False)
save("jp2_bw.jp2", IMGJ, "JPEG2000", color_mode="BW", color_depth="8", quality=90, jpeg2k_codec="JP2")
save("webp_q90_rgba.webp", IMGJ, "WEBP", color_mode="RGBA", quality=90)
save("webp_q100_rgba.webp", IMGJ, "WEBP", color_mode="RGBA", quality=100)
save("webp_q50_rgb.webp", IMGJ, "WEBP", color_mode="RGB", quality=50)
save("exr_zip_half.exr", IMGF, "OPEN_EXR", color_mode="RGBA", color_depth="16", exr_codec="ZIP")
for codec in ("DWAA", "B44", "PXR24"):
    save("exr_%s.exr" % codec.lower(), IMGF, "OPEN_EXR", color_mode="RGBA", color_depth="16", exr_codec=codec)
save("exr_pxr24_float.exr", IMGF, "OPEN_EXR", color_mode="RGB", color_depth="32", exr_codec="PXR24")


# --- OpenImageIO's writers ---
def oiio_write(name, w, h, nc, fmt, attrs=None, tile=None, src=None, chnames=None):
    path = os.path.join(out, name)
    spec = oiio.ImageSpec(w, h, nc, fmt)
    if chnames:
        spec.channelnames = chnames
    for k, v in (attrs or {}).items():
        spec.attribute(k, v)
    if tile:
        spec.tile_width, spec.tile_height = tile, tile
    p = src or pattern(w, h, fmt in ("float", "half"))
    o = oiio.ImageOutput.create(path)
    if not o or not o.open(path, spec):
        print("oiio: não gravou", name, oiio.geterror())
        return None
    import array
    buf = array.array("f", [c for q in p for c in (q[:nc] if nc >= 3 else [q[0]] * nc)])
    o.write_image(buf)
    o.close()
    write_ref(path)
    print("oiio:", name, os.path.getsize(path))
    return path


for comp in ("dwab", "dwaa:200", "b44a", "rle", "zips", "piz", "none"):
    oiio_write("exr_%s%s.exr" % (comp.split(":")[0], "" if ":" not in comp else "_q200"), W, H, 4, "half",
               {"compression": comp})
oiio_write("exr_tiled_zip.exr", W, H, 4, "half", {"compression": "zip"}, tile=16)
oiio_write("exr_tiled_float_piz.exr", W, H, 4, "float", {"compression": "piz"}, tile=16)
oiio_write("exr_dwaa_float.exr", W, H, 3, "float", {"compression": "dwaa"})
# two parts: the reader takes the first
path = os.path.join(out, "exr_multipart.exr")
specs = [oiio.ImageSpec(W, H, 4, "half"), oiio.ImageSpec(W, H, 3, "half")]
specs[0].attribute("name", "beauty")
specs[1].attribute("name", "extra")
o = oiio.ImageOutput.create(path)
if o.open(path, specs):
    import array
    o.write_image(array.array("f", [c for q in pattern(W, H, True) for c in q]))
    o.open(path, specs[1], "AppendSubimage")
    o.write_image(array.array("f", [0.5] * (W * H * 3)))
    o.close()
    write_ref(path)
    print("oiio: exr_multipart.exr")
oiio_write("tiff_float_zip.tif", W, H, 4, "float", {"compression": "zip"})
oiio_write("tiff_tiled_lzw.tif", W, H, 3, "uint8", {"compression": "lzw"}, tile=16)
oiio_write("tiff16_gray.tif", W, H, 1, "uint16", {"compression": "zip"})
oiio_write("webp_oiio_lossless.webp", W, H, 4, "uint8", {"compression": "lossless"})
oiio_write("sgi_rle.sgi", W, H, 4, "uint8", {"compression": "rle"})
oiio_write("sgi_16.sgi", W, H, 3, "uint16", {})
oiio_write("tga_oiio_rle.tga", W, H, 4, "uint8", {"compression": "rle"})


# --- DDS with random blocks (decoded by OpenImageIO for the reference) ---
def dds_header(w, h, fourcc=None, pitch_or_linear=0, dx10=None, masks=None, bpp=0):
    flags = 0x1 | 0x2 | 0x4 | 0x1000
    pf_flags = 0
    if fourcc:
        pf_flags |= 0x4
    if masks:
        pf_flags |= 0x40 | (0x1 if masks[3] else 0)
    hdr = struct.pack("<4s7I44x", b"DDS ", 124, flags, h, w, pitch_or_linear, 0, 1)
    pf = struct.pack("<2I4s5I", 32, pf_flags, (fourcc or b"\0\0\0\0"), bpp, *(masks or (0, 0, 0, 0)))
    caps = struct.pack("<4I4x", 0x1000, 0, 0, 0)
    d = hdr + pf + caps
    if dx10 is not None:
        d += struct.pack("<5I", dx10, 3, 0, 1, 0)
    return d


rng = random.Random(1234)
DW, DH = 32, 24
nblocks = (DW // 4) * (DH // 4)
for name, fourcc, dx10, bsize in (("bc1", b"DXT1", None, 8), ("bc2", b"DXT3", None, 16), ("bc3", b"DXT5", None, 16),
                                  ("bc4", b"ATI1", None, 8), ("bc5", b"ATI2", None, 16), ("bc7", b"DX10", 98, 16),
                                  ("bc6h_uf16", b"DX10", 95, 16), ("bc6h_sf16", b"DX10", 96, 16)):
    data = bytes(rng.getrandbits(8) for _ in range(nblocks * bsize))
    path = os.path.join(out, "dds_%s.dds" % name)
    with open(path, "wb") as f:
        f.write(dds_header(DW, DH, fourcc, len(data), dx10) + data)
    try:
        write_ref(path)
        print("dds:", name)
    except Exception as e:
        print("dds: OIIO não leu", name, e)
        os.remove(path)
# uncompressed A8R8G8B8
src = pattern(DW, DH)
data = bytearray()
for p in src:
    r, g, b, a = (min(max(int(round(c * 255)), 0), 255) for c in p)
    data += bytes((b, g, r, a))
path = os.path.join(out, "dds_argb8.dds")
with open(path, "wb") as f:
    f.write(dds_header(DW, DH, None, DW * 4, None, (0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000), 32) + data)
write_ref(path)


# --- PSD (composite image): 8-bit RGBA with RLE, 16-bit RGB raw, 8-bit greyscale ---
def psd(name, w, h, nch, depth, mode, rle):
    src = pattern(w, h)
    chans = []
    for c in range(nch):
        vals = []
        for p in src:
            v = p[c] if mode == 3 else (0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2] if c == 0 else p[3])
            vals.append(min(max(int(round(v * (255 if depth == 8 else 65535))), 0), 255 if depth == 8 else 65535))
        chans.append(vals)
    d = bytearray(b"8BPS" + struct.pack(">H6xHIIHH", 1, nch, h, w, depth, mode))
    d += struct.pack(">I", 0) + struct.pack(">I", 0) + struct.pack(">I", 0)  # color mode, resources, layers
    if not rle:
        d += struct.pack(">H", 0)
        for vals in chans:
            for v in vals:
                d += struct.pack(">B" if depth == 8 else ">H", v)
    else:
        rows = []
        for vals in chans:
            for y in range(h):
                row = bytes(vals[y * w:(y + 1) * w])
                enc = bytearray()
                i = 0
                while i < len(row):
                    j = i
                    while j < len(row) and j - i < 128 and row[j] == row[i]:
                        j += 1
                    if j - i >= 2:
                        enc += bytes((257 - (j - i), row[i]))
                        i = j
                    else:
                        j = i
                        while j < len(row) and j - i < 128 and (j + 1 >= len(row) or row[j] != row[j + 1]):
                            j += 1
                        if j == i:
                            j = i + 1
                        enc += bytes((j - i - 1,)) + row[i:j]
                        i = j
                rows.append(bytes(enc))
        d += struct.pack(">H", 1) + b"".join(struct.pack(">H", len(r)) for r in rows) + b"".join(rows)
    path = os.path.join(out, name)
    with open(path, "wb") as f:
        f.write(d)
    write_ref(path)
    print("psd:", name)


psd("psd8_rgba_rle.psd", W, H, 4, 8, 3, True)
psd("psd16_rgb.psd", W, H, 3, 16, 3, False)
psd("psd8_gray.psd", W, H, 1, 8, 1, False)
print("pronto:", out)
