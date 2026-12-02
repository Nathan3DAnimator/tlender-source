# Checks a deep EXR written by Tlender (P5) with an independent reader: OpenImageIO (the module Blender's Python
# brings). Reads the file as a deep image and compares the sample count of every pixel and the flattened RGBA with
# what Tlender wrote beside it.
#   tlender_tests deep-exr out.exr samples.raw
#   blender -b --factory-startup --python tools/oiio_deep_exr.py -- out.exr samples.raw
import struct
import sys

import OpenImageIO as oiio


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    exr, raw = args[0], args[1]
    inp = oiio.ImageInput.open(exr)
    if not inp:
        print("RESULTADO: FALHOU (o OpenImageIO não abriu:", oiio.geterror(), ")")
        return
    spec = inp.spec()
    print("OpenImageIO", oiio.VERSION_STRING, "| deep:", spec.deep, "| canais:", spec.channelnames, "| tamanho:", spec.width, "x", spec.height,
          "| compressão:", spec.getattribute("compression"))
    dd = inp.read_native_deep_image()
    inp.close()
    with open(raw, "rb") as f:
        w, h = struct.unpack("<2i", f.read(8))
        counts = struct.unpack("<%dI" % (w * h), f.read(4 * w * h))
        flat = struct.unpack("<%df" % (w * h * 4), f.read(16 * w * h))
    names = list(spec.channelnames)
    ci = {n: names.index(n) for n in ("R", "G", "B", "A", "Z")}
    bad_counts = 0
    worst = 0.0
    total = 0
    unsorted_z = 0
    for p in range(w * h):
        n = dd.samples(p)
        total += n
        if n != counts[p]:
            bad_counts += 1
            continue
        tr = 1.0
        acc = [0.0, 0.0, 0.0, 0.0]
        zprev = -1.0
        for s in range(n):
            a = dd.deep_value(p, ci["A"], s)
            for k, c in enumerate(("R", "G", "B")):
                acc[k] += dd.deep_value(p, ci[c], s) * tr
            acc[3] += a * tr
            tr *= 1.0 - a
            z = dd.deep_value(p, ci["Z"], s)
            if z < zprev:
                unsorted_z += 1
            zprev = z
        for k in range(4):
            worst = max(worst, abs(acc[k] - flat[p * 4 + k]))
    print("amostras lidas: %d em %d pixels; pixels com contagem diferente: %d; Z fora de ordem: %d; achatado x Tlender: diferença máxima %.5f" % (
        total, w * h, bad_counts, unsorted_z, worst))
    ok = spec.deep and spec.width == w and spec.height == h and bad_counts == 0 and unsorted_z == 0 and worst < 3e-3
    print("RESULTADO: %s" % ("OK" if ok else "FALHOU"))


main()
