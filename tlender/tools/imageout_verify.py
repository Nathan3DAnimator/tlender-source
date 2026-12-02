# Opens every file written by `tlender_tests imageout-export <folder>` in Blender and compares its pixels with the
# test image (expected.bin: the scene-linear and the display floats), and the movies by frame count, fps and color.
#   blender -b --factory-startup --python tools/imageout_verify.py -- <folder>
# One line per file; the exit code is the number of failures.
import bpy, os, sys, struct, math

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
folder = argv[0]
with open(os.path.join(folder, "expected.bin"), "rb") as f:
    w, h = struct.unpack("<2i", f.read(8))
    n = w * h * 3
    lin = struct.unpack("<%df" % n, f.read(n * 4))
    disp = struct.unpack("<%df" % n, f.read(n * 4))


def expected(x, y, c, comps, linear):
    s = lin if linear else disp
    i = (y * w + x) * 3
    if comps == 1:
        v = 0.2126 * s[i] + 0.7152 * s[i + 1] + 0.0722 * s[i + 2]
    else:
        v = s[i + c] if c < 3 else 1.0
    return v if linear else min(max(v, 0.0), 1.0)


# file name prefix -> (linear data, components, tolerance kind, tolerance)
RULES = [
    ("png16", False, None, "abs", 0.5 / 65535 + 1e-6),
    ("png8_bw", False, 1, "abs", 0.5 / 255 + 1e-6),
    ("png8", False, None, "abs", 0.5 / 255 + 1e-6),
    ("jpeg_bw", False, 1, "psnr", 38.0),
    ("jpeg", False, None, "psnr", 30.0),
    ("bmp_bw", False, 1, "abs", 0.5 / 255 + 1e-6),
    ("bmp", False, None, "abs", 0.5 / 255 + 1e-6),
    ("tga", False, None, "abs", 0.5 / 255 + 1e-6),
    ("tiff16", False, None, "abs", 0.5 / 65535 + 1e-6),
    ("tiff8", False, None, "abs", 0.5 / 255 + 1e-6),
    ("exr_bw", True, 1, "rel", 1e-3),
    ("exr_float", True, None, "rel", 1e-6),
    ("exrml_float", True, None, "rel", 1e-6),
    ("exr", True, None, "rel", 1e-3),
    ("hdr", True, None, "rgbe", 1.0 / 128),
    ("iris_bw", False, 1, "abs", 0.5 / 255 + 1e-6),
    ("iris", False, None, "abs", 0.5 / 255 + 1e-6),
    ("dpx10_log", True, None, "absl", 0.52 / 1023),
    ("dpx10", True, None, "absl", 0.52 / 1023),
    ("dpx12_bw", True, 1, "absl", 0.6 / 4095),  # Blender reads 12 bits as code * 16 / 65535
    ("dpx12", True, None, "absl", 0.6 / 4095),
    ("dpx16", True, None, "absl", 0.5 / 65535 + 1e-5),
    ("dpx8", True, None, "absl", 0.5 / 255 + 1e-5),
    ("cineon", True, None, "absl", 3.0 / 255),
    ("jp2_lossless", False, None, "abs", 0.5 / 255 + 1e-6),
    ("j2k_16", False, None, "abs", 0.5 / 65535 + 1e-6),
    ("jp2", False, None, "psnr", 30.0),
    ("webp_bw", False, 1, "abs", 0.5 / 255 + 1e-6),
    ("webp", False, None, "abs", 0.5 / 255 + 1e-6),
]

fails = 0
for name in sorted(os.listdir(folder)):
    path = os.path.join(folder, name)
    base, ext = os.path.splitext(name)
    if name == "expected.bin":
        continue
    if base.startswith("video_"):
        try:
            clip = bpy.data.movieclips.load(path)
            frames, fps = clip.frame_duration, clip.fps
            img = bpy.data.images.load(path)
            img.source = "MOVIE"
            img.colorspace_settings.name = "Non-Color"
            iw, ih = img.size
            px = [0.0] * (iw * ih * 4)
            img.pixels.foreach_get(px)
            # frame 1: R = x / w, G = y / h (top row first), B = 0, at a few points away from the edges
            worst = 0.0
            for (fx, fy) in [(0.25, 0.25), (0.5, 0.5), (0.75, 0.6), (0.3, 0.8)]:
                x, y = int(fx * iw), int(fy * ih)
                i = ((ih - 1 - y) * iw + x) * 4
                want = ((x * 255 // iw) / 255.0, (y * 255 // ih) / 255.0, 0.0)
                worst = max(worst, max(abs(px[i + k] - want[k]) for k in range(3)))
            ok = frames == 48 and abs(fps - 24) < 0.01 and (iw, ih) == (320, 180) and worst < 8.0 / 255
            print("%-22s %s  %d quadros, %.3f fps, %dx%d, cor %.1f níveis" % (name, "OK" if ok else "FALHOU", frames, fps,
                                                                            iw, ih, worst * 255))
        except Exception as e:
            ok = False
            print("%-22s FALHOU  %s" % (name, e))
        fails += not ok
        continue
    if base.startswith("exrml"):  # multilayer: Blender sees a render layer; the values through its OpenImageIO
        try:
            img = bpy.data.images.load(path)
            try:
                img.pixels[0]
            except Exception:
                pass
            tree = bpy.data.node_groups.new("verify", "CompositorNodeTree")
            node = tree.nodes.new("CompositorNodeImage")
            node.image = img
            outs = [o.name for o in node.outputs]
            import OpenImageIO as oiio
            inp = oiio.ImageInput.open(path)
            spec = inp.spec()
            data = inp.read_image(0, 0, 0, spec.nchannels, "float")
            names = list(spec.channelnames)
            worst = 0.0
            for y in range(h):
                for x in range(w):
                    for c, ch in enumerate("RGBA"):
                        k = names.index("ViewLayer.Combined." + ch)
                        want = expected(x, y, c, 4, True)
                        got = float(data[y][x][k])
                        worst = max(worst, abs(got - want) / max(abs(want), 1e-3))
            tol = 1e-6 if "float" in base else 1e-3
            ok = img.type == "MULTILAYER" and "Combined" in outs and worst <= tol
            print("%-22s %s  %s, saídas %s, erro relativo %.3g" % (name, "OK" if ok else "FALHOU", img.type, outs, worst))
        except Exception as e:
            ok = False
            print("%-22s FALHOU  %s" % (name, e))
        fails += not ok
        continue
    rule = next((r for r in RULES if base.startswith(r[0])), None)
    if not rule:
        continue
    _, linear, comps, kind, tol = rule
    try:
        img = bpy.data.images.load(path)
        if not linear:
            img.colorspace_settings.name = "Non-Color"
        iw, ih = img.size
        px = [0.0] * (iw * ih * 4)
        img.pixels.foreach_get(px)
    except Exception as e:
        print("%-22s FALHOU  %s" % (name, e))
        fails += 1
        continue
    if (iw, ih) != (w, h):
        print("%-22s FALHOU  tamanho %dx%d" % (name, iw, ih))
        fails += 1
        continue
    nc = comps or 3
    worst, se, cnt, where = 0.0, 0.0, 0, None
    for y in range(h):
        for x in range(w):
            i = ((h - 1 - y) * w + x) * 4  # Blender's rows start at the bottom
            if kind == "rgbe":
                m = max(max(lin[(y * w + x) * 3 + k], 0.0) for k in range(3))
                for c in range(3):
                    want = max(lin[(y * w + x) * 3 + c], 0.0)
                    d = abs(px[i + c] - want) / m if m > 0 else abs(px[i + c])
                    worst = max(worst, d)
                continue
            for c in range(nc):
                want = expected(x, y, c, nc, linear)
                if kind == "absl":
                    want = min(max(want, 0.0), 1.0)
                got = px[i + c]
                d = abs(got - want)
                if kind == "rel":
                    d /= max(abs(want), 1e-3)
                if d > worst:
                    where = (x, y, c, got, want)
                worst = max(worst, d)
                se += (got - want) ** 2
                cnt += 1
    if kind == "psnr":
        psnr = 10 * math.log10(1.0 / (se / cnt + 1e-12))
        ok = psnr > tol
        print("%-22s %s  %.1f dB" % (name, "OK" if ok else "FALHOU", psnr))
    else:
        ok = worst <= tol
        unit = 255 if kind in ("abs", "absl") else 1
        print("%-22s %s  máx %.4g%s%s" % (name, "OK" if ok else "FALHOU", worst * unit, " níveis de 8 bits" if unit == 255 else "",
                                          "" if ok or not where else "  (x %d y %d canal %d: %.5f, esperado %.5f)" % where))
    fails += not ok
print("falhas:", fails)
sys.exit(min(fails, 100))
