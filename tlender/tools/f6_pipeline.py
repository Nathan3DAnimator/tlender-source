# F6 Pipeline: FBX, USD, Alembic and glTF round trips between Tlender and the installed Blender, with numbers
# (notas-dev/f6-pipeline.md).
#   python tools/f6_pipeline.py <out_dir> [--blender <blender.exe>] [--tests <tlender_tests.exe>] [--skip-scene] [-v]
# Three columns per format, each compared with what Blender sees in the original scene (truth.json):
#   ctrl  Blender exports -> Blender imports     (what the format itself keeps)
#   imp   Blender exports -> Tlender imports
#   exp   Tlender opens scene.blend, exports -> Blender imports   ("blend": that opening itself)
# Write the outputs in a temporary folder: nothing here belongs in the repository.
import argparse
import glob
import json
import math
import os
import subprocess
import sys

FORMATS = [("FBX", "fbx"), ("USD", "usdc"), ("ABC", "abc"), ("glTF", "glb")]
FRAMES = ["1", "7", "13", "19", "24"]


def run(cmd, log, env=None, cwd=None):
    with open(log, "w", encoding="utf-8", errors="replace") as fp:
        code = subprocess.run(cmd, stdout=fp, stderr=subprocess.STDOUT, env=env, cwd=cwd, timeout=600).returncode
    return code


def find_blender():
    if os.environ.get("TLENDER_BLENDER"):
        return os.environ["TLENDER_BLENDER"]
    found = sorted(glob.glob(os.path.join(os.environ.get("ProgramFiles", ""), "Blender Foundation", "Blender *",
                                          "blender.exe")))
    return found[-1] if found else "blender"


def dist(a, b):
    return math.dist(a, b)


def near(points, p, tol):
    """Indices of the points within tol of p; else the nearest one."""
    d = [dist(q, p) for q in points]
    best = min(range(len(d)), key=d.__getitem__)
    hit = [i for i, x in enumerate(d) if x <= tol]
    return (hit or [best]), d[best]


def lookup(objs, name):
    if name in objs:
        return objs[name]
    low = {k.lower(): v for k, v in objs.items()}
    return low.get(name.lower())


def compare(truth, got):
    m = {}
    notes = []

    def worst(key, value, who=""):
        if key not in m or value > m[key]:
            m[key] = value
            m.setdefault("_who", {})[key] = who

    def count(key, ok, who=""):
        a, b = m.get(key, (0, 0))
        m[key] = (a + (1 if ok else 0), b + 1)
        if not ok:
            notes.append("%s: %s" % (key, who))

    objs = got["objects"]
    for name, t in truth["objects"].items():
        g = lookup(objs, name)
        # Blender's USD and glTF importers give some objects an Empty with the data in a child "<name>.001"
        child = lookup(objs, name + ".001")
        if g is not None and child is not None and g["type"] == "EMPTY" and child["type"] == t["type"] != "EMPTY":
            g = dict(child, parent=g["parent"], parent_bone=g["parent_bone"])
        elif g is not None and g["parent"].endswith(".001"):
            g = dict(g, parent=g["parent"][:-4])
        count("objetos", g is not None, name)
        if g is None:
            continue
        count("tipo", g["type"] == t["type"], "%s %s->%s" % (name, t["type"], g["type"]))
        count("pai", g["parent"] == t["parent"] and g["parent_bone"] == t["parent_bone"],
              "%s %s/%s->%s/%s" % (name, t["parent"], t["parent_bone"], g["parent"], g["parent_bone"]))
        if t["type"] in ("CAMERA", "LIGHT", "EMPTY", "ARMATURE") and g["type"] == t["type"]:
            for f in FRAMES:
                a, b = t["world"][f], g["world"][f]
                worst("mundo", max(abs(x - y) for x, y in zip(a, b)), "%s q%s" % (name, f))
        if t["type"] == "CAMERA" and "camera" in g:
            worst("lente_mm", abs(t["camera"]["lens"] - g["camera"]["lens"]), name)
        if t["type"] == "LIGHT" and "light" in g:
            a, b = t["light"], g["light"]
            count("luz_tipo", a["type"] == b["type"], "%s %s->%s" % (name, a["type"], b["type"]))
            worst("luz_energia_rel", abs(a["energy"] - b["energy"]) / a["energy"],
                  "%s %g->%g" % (name, a["energy"], b["energy"]))
            worst("luz_cor", max(abs(x - y) for x, y in zip(a["color"], b["color"])), name)
            for k in ("spot_size", "spot_blend", "size"):
                if k in a:
                    worst("luz_forma", abs(a[k] - b.get(k, 0.0)), "%s %s %g->%g" % (name, k, a[k], b.get(k, 0.0)))
        if t["type"] == "ARMATURE" and "bones" in g:
            for bn, tb in t["bones"].items():
                gb = g["bones"].get(bn)
                count("ossos", gb is not None and gb["parent"] == tb["parent"], bn)
                if gb is None:
                    continue
                for f in FRAMES:
                    (h0, t0), (h1, t1) = tb["eval"][f], gb["eval"][f]
                    worst("osso_cabeca", dist(h0, h1), "%s q%s" % (bn, f))
                    d0 = [(b - a) / dist(h0, t0) for a, b in zip(h0, t0)]
                    ln = dist(h1, t1) or 1.0
                    d1 = [(b - a) / ln for a, b in zip(h1, t1)]
                    worst("osso_direcao", dist(d0, d1), "%s q%s" % (bn, f))
        if t["type"] == "MESH" and g.get("mesh"):
            tm, gm = t["mesh"], g["mesh"]
            m["verts"] = tuple(map(sum, zip(m.get("verts", (0, 0)), (len(gm["rest"]), len(tm["rest"])))))
            m["faces"] = tuple(map(sum, zip(m.get("faces", (0, 0)), (len(gm["faces"]), len(tm["faces"])))))
            tol = 1e-3
            tmap = []
            for i, p in enumerate(tm["rest"]):
                hit, d = near(gm["rest"], p, tol)
                tmap.append(hit)
                worst("repouso", d, name)
            back = [near(tm["rest"], p, tol)[0][0] for p in gm["rest"]]
            for f in FRAMES:
                te, ge = tm["eval"].get(f), gm["eval"].get(f)
                if not ge:
                    count("avaliada", False, "%s q%s" % (name, f))
                    continue
                for j, i in enumerate(back):
                    worst("pos_quadro", dist(ge[j], te[i]), "%s q%s" % (name, f))
                for i, hit in enumerate(tmap):
                    worst("pos_quadro", min(dist(ge[j], te[i]) for j in hit), "%s q%s" % (name, f))
            # corners: each truth corner (position, uv, material) has to exist
            corners = {}
            for face in gm["faces"]:
                for v, uv in zip(face["v"], face["uv"]):
                    corners.setdefault(back[v], []).append((uv, face["m"], face["s"]))
            bad_mat = bad_smooth = 0
            total = 0
            for face in tm["faces"]:
                for v, uv in zip(face["v"], face["uv"]):
                    total += 1
                    c = corners.get(v, [])
                    worst("uv", min((dist(uv, x[0]) for x in c), default=9.0), name)
                    if not any(x[1] == face["m"] for x in c):
                        bad_mat += 1
                    if not any(x[2] == face["s"] for x in c):
                        bad_smooth += 1
            a, b = m.get("suave", (0, 0))
            m["suave"] = (a + total - bad_smooth, b + total)
            if bad_smooth:
                notes.append("suave: %s %d/%d cantos" % (name, bad_smooth, total))
            a, b = m.get("mat_face", (0, 0))
            m["mat_face"] = (a + total - bad_mat, b + total)
            if bad_mat:
                notes.append("mat_face: %s %d/%d cantos" % (name, bad_mat, total))
            if t["mesh"]["weights"]:
                for gn, tw in tm["weights"].items():
                    gw = gm["weights"].get(gn)
                    for i, w in enumerate(tw):
                        for j in tmap[i]:
                            worst("pesos", abs(w - (gw[j] if gw else 0.0)), "%s %s v%d" % (name, gn, i))
            for k in tm["shape_keys"]:
                count("shape_keys", k in gm["shape_keys"], "%s %s" % (name, k))
    for name, t in truth["materials"].items():
        g = got["materials"].get(name)
        count("materiais", g is not None, name)
        if g is None:
            continue
        if "base_color" not in t["textures"]:
            worst("mat_valor", max(abs(x - y) for x, y in zip(t["base_color"], g["base_color"])), name + " cor")
        for k in ("metallic", "roughness"):
            if k not in t["textures"] and k not in g["textures"]:  # a linked input has no value of its own
                worst("mat_valor", abs(t[k] - g[k]), "%s %s %g->%g" % (name, k, t[k], g[k]))
        for k, img in t["textures"].items():
            have = g["textures"].get(k, "")
            count("texturas", bool(have), "%s %s %s->%s" % (name, k, img, have or "-"))
    extra = [n for n in objs if lookup(truth["objects"], n) is None]
    if extra:
        notes.append("objetos a mais: " + ", ".join(extra))
    worst("fps", abs(truth["fps"] - got["fps"]))
    if truth["range"] != got["range"]:
        notes.append("intervalo %s -> %s" % (truth["range"], got["range"]))
    return m, notes


ROWS = ["objetos", "tipo", "pai", "mundo", "verts", "faces", "repouso", "pos_quadro", "avaliada", "uv", "mat_face",
        "suave",        "pesos", "shape_keys", "ossos", "osso_cabeca", "osso_direcao", "materiais", "mat_valor", "texturas", "lente_mm",
        "luz_tipo", "luz_energia_rel", "luz_cor", "luz_forma", "fps"]


def cell(v):
    if v is None:
        return "-"
    if isinstance(v, tuple):
        return "%d/%d" % v
    return "%.2g" % v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--blender", default=None)
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--tests", default=os.path.join(here, "..", "build-dev", "Release", "tlender_tests.exe"))
    ap.add_argument("--skip-scene", action="store_true")
    ap.add_argument("-v", action="store_true", help="print every mismatch and where each worst value is")
    args = ap.parse_args()
    out = os.path.abspath(args.out)
    os.makedirs(os.path.join(out, "work"), exist_ok=True)
    work = os.path.join(out, "work")
    blender = args.blender or find_blender()
    tests = os.path.abspath(args.tests)
    env = dict(os.environ, BLENDER_USER_RESOURCES=os.path.join(work, "blender_user"))
    script = os.path.join(here, "f6_blender.py")
    P = lambda *a: os.path.join(out, *a)

    def bl(extra, log, product):
        if os.path.exists(product):
            os.remove(product)
        run([blender, "-b", "--factory-startup", "--python-exit-code", "1", "--python", script, "--"] + extra,
            os.path.join(work, log), env=env)
        if not os.path.exists(product):
            print("FALHOU no Blender (ver %s)" % os.path.join(work, log))

    def tl(src, dumpfile, exports, log):
        if os.path.exists(dumpfile):
            os.remove(dumpfile)
        code = run([tests, "f6-dump", src, dumpfile] + exports, os.path.join(work, log), cwd=work)
        if code:
            print("FALHOU no Tlender (código %d, ver %s)" % (code, os.path.join(work, log)))

    if not args.skip_scene:
        bl(["scene", out], "scene.log", P("scene.glb"))
    # each side imports a copy of the file: importers write the embedded textures next to it
    tl(P("scene.blend"), P("imp_blend.json"), [P("tl." + e) for _, e in FORMATS], "tl_blend.log")
    for name, ext in FORMATS:
        bl(["dump", P("scene." + ext), P("ctrl_%s.json" % ext)], "ctrl_%s.log" % ext, P("ctrl_%s.json" % ext))
        tl(P("scene." + ext), P("imp_%s.json" % ext), [], "imp_%s.log" % ext)
        bl(["dump", P("tl." + ext), P("exp_%s.json" % ext)], "exp_%s.log" % ext, P("exp_%s.json" % ext))

    truth = json.load(open(P("truth.json"), encoding="utf-8"))
    cols = [("blend", "imp_blend.json")]
    for name, ext in FORMATS:
        cols += [(name + " ctrl", "ctrl_%s.json" % ext), (name + " imp", "imp_%s.json" % ext),
                 (name + " exp", "exp_%s.json" % ext)]
    results = {}
    for label, fn in cols:
        if os.path.exists(P(fn)):
            results[label] = compare(truth, json.load(open(P(fn), encoding="utf-8")))
    groups = [["blend"]] + [[n + " ctrl", n + " imp", n + " exp"] for n, _ in FORMATS]
    print("Blender: %s" % blender)
    for g in groups:
        have = [c for c in g if c in results]
        print()
        print("| medida | " + " | ".join(have) + " |")
        print("|---" * (len(have) + 1) + "|")
        for r in ROWS:
            if any(r in results[c][0] for c in have):
                print("| %s | %s |" % (r, " | ".join(cell(results[c][0].get(r)) for c in have)))
    if args.v:
        for label, (m, notes) in results.items():
            print("\n== %s" % label)
            for n in notes[:60]:
                print("  " + n)
            for k, who in m.get("_who", {}).items():
                if isinstance(m[k], float) and m[k] > 2e-3:
                    print("  pior %s = %.4g em %s" % (k, m[k], who))


if __name__ == "__main__":
    main()
