# Writes the README charts (img/*-<lang>.svg) for en, pt and es from the measured numbers below.
#   python tlender/github-readme/charts.py tlender/github-readme/img
# The numbers come from notas-dev (formatos-de-troca..., compilacao-dos-kernels-e-motion-blur, malhas-enormes...).
import sys, os
out = sys.argv[1]
os.makedirs(out, exist_ok=True)

STYLE = """<style>
.bg{fill:#fcfcfb}.t1{fill:#0b0b0b}.t2{fill:#52514e}.mu{fill:#898781}.grid{stroke:#e4e3df}.base{stroke:#898781}
.s1{fill:#2a78d6}.s2{fill:#eb6834}
@media (prefers-color-scheme: dark){.bg{fill:#1a1a19}.t1{fill:#f0efec}.t2{fill:#c3c2b7}.grid{stroke:#383835}
.s1{fill:#3987e5}.s2{fill:#d95926}}
text{font-family:-apple-system,'Segoe UI',Helvetica,Arial,sans-serif}
</style>"""

# (key, Blender seconds, Tlender seconds)
SPEED = [("extrude", 2.4, 0.1), ("gltf_exp", 7.7, 0.45), ("gltf_imp", 5.9, 0.75), ("obj_exp", 0.992, 0.175),
         ("fbx_imp", 0.80, 0.18), ("render", 11.9, 2.87), ("usda_exp", 2.57, 0.66), ("render_mb", 13.6, 5.23),
         ("obj_imp", 0.529, 0.206)]
RENDER = [("heavy", 2.87, 11.9), ("heavy_mb", 5.23, 13.6)]

T = {
    "pt": dict(dec=",", vs="contra",
        title1="Quantas vezes o Tlender é mais rápido que o Blender",
        sub1="Mesma máquina (RTX 3060, 16 threads); Blender 5.1. Barra maior = Tlender mais rápido.",
        extrude="Extrudar numa malha de 2 M vértices (aprox.)", gltf_exp="Exportar glTF (1,37 M triângulos, rig de 300 ossos)",
        gltf_imp="Importar glTF (a mesma cena)", obj_exp="Exportar OBJ (2 M triângulos)", fbx_imp="Importar FBX (1 M triângulos)",
        render="Render GPU, cena pesada (vs Cycles OptiX)", usda_exp="Exportar USDA",
        render_mb="Render GPU com motion blur (vs Cycles OptiX)", obj_imp="Importar OBJ (2 M triângulos)",
        title2="Tempo de render na GPU (menor é melhor)",
        sub2="Ray Tracing do Tlender contra o Cycles 5.1 com OptiX, mesma cena e mesma RTX 3060.",
        heavy="Cena pesada (1,59 M triângulos, 1080p, 256 amostras)",
        heavy_mb="A mesma cena com motion blur (100 objetos em movimento)", blender="Blender Cycles"),
    "en": dict(dec=".", vs="vs",
        title1="How many times faster Tlender is than Blender",
        sub1="Same machine (RTX 3060, 16 threads); Blender 5.1. Longer bar = Tlender faster.",
        extrude="Extrude on a 2 M vertex mesh (approx.)", gltf_exp="Export glTF (1.37 M triangles, 300-bone rig)",
        gltf_imp="Import glTF (same scene)", obj_exp="Export OBJ (2 M triangles)", fbx_imp="Import FBX (1 M triangles)",
        render="GPU render, heavy scene (vs Cycles OptiX)", usda_exp="Export USDA",
        render_mb="GPU render with motion blur (vs Cycles OptiX)", obj_imp="Import OBJ (2 M triangles)",
        title2="GPU render time (lower is better)",
        sub2="Tlender's Ray Tracing vs Cycles 5.1 with OptiX, same scene and same RTX 3060.",
        heavy="Heavy scene (1.59 M triangles, 1080p, 256 samples)",
        heavy_mb="Same scene with motion blur (100 moving objects)", blender="Blender Cycles"),
    "es": dict(dec=",", vs="frente a",
        title1="Cuántas veces Tlender es más rápido que Blender",
        sub1="Misma máquina (RTX 3060, 16 hilos); Blender 5.1. Barra más larga = Tlender más rápido.",
        extrude="Extruir en una malla de 2 M vértices (aprox.)", gltf_exp="Exportar glTF (1,37 M triángulos, rig de 300 huesos)",
        gltf_imp="Importar glTF (la misma escena)", obj_exp="Exportar OBJ (2 M triángulos)", fbx_imp="Importar FBX (1 M triángulos)",
        render="Render GPU, escena pesada (vs Cycles OptiX)", usda_exp="Exportar USDA",
        render_mb="Render GPU con motion blur (vs Cycles OptiX)", obj_imp="Importar OBJ (2 M triángulos)",
        title2="Tiempo de render en GPU (menos es mejor)",
        sub2="Ray Tracing de Tlender frente a Cycles 5.1 con OptiX, misma escena y misma RTX 3060.",
        heavy="Escena pesada (1,59 M triángulos, 1080p, 256 muestras)",
        heavy_mb="La misma escena con motion blur (100 objetos en movimiento)", blender="Blender Cycles"),
}

def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;")

def chart_speed(L):
    fmt = lambda x, d=1: f"{x:.{d}f}".replace(".", L["dec"])
    tm = lambda v: f"{fmt(v*1000,0)} ms" if v < 1 else f"{fmt(v, 2 if v < 10 else 1)} s"
    rows = sorted(SPEED, key=lambda r: -(r[1] / r[2]))
    W, left, right, top, rowh = 900, 360, 230, 70, 34
    H = top + rowh * len(rows) + 50
    pw = W - left - right
    sx = lambda v: left + pw * v / 25.0
    s = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" role="img" '
         f'aria-label="{esc(L["title1"])}">', STYLE, f'<rect class="bg" width="{W}" height="{H}" rx="8"/>',
         f'<text class="t1" x="24" y="34" font-size="20" font-weight="600">{esc(L["title1"])}</text>',
         f'<text class="t2" x="24" y="56" font-size="13">{esc(L["sub1"])}</text>']
    for v in (5, 10, 15, 20, 25):
        x = sx(v)
        s.append(f'<line class="grid" x1="{x}" y1="{top-6}" x2="{x}" y2="{top+rowh*len(rows)}" stroke-width="1"/>')
        s.append(f'<text class="mu" x="{x}" y="{top+rowh*len(rows)+18}" font-size="12" text-anchor="middle">{v}×</text>')
    for i, (key, b, t) in enumerate(rows):
        y = top + i * rowh
        sp = b / t
        x1 = sx(sp)
        s.append(f'<text class="t1" x="{left-12}" y="{y+rowh/2+5}" font-size="13" text-anchor="end">{esc(L[key])}</text>')
        s.append(f'<path class="s1" d="M{left},{y+7} H{x1-4} a4,4 0 0 1 4,4 V{y+rowh-11} a4,4 0 0 1 -4,4 H{left} Z"/>')
        s.append(f'<text class="t1" x="{x1+8}" y="{y+rowh/2+5}" font-size="13" font-weight="600">{fmt(sp)}×'
                 f'<tspan class="t2" font-weight="400"> {tm(t)} {L["vs"]} {tm(b)}</tspan></text>')
    s.append(f'<line class="base" x1="{left}" y1="{top-6}" x2="{left}" y2="{top+rowh*len(rows)}" stroke-width="1"/></svg>')
    return "\n".join(s)

def chart_render(L):
    fmt = lambda x, d=1: f"{x:.{d}f}".replace(".", L["dec"])
    W, left, top, barh, gap, ggap = 900, 24, 96, 22, 2, 46
    H = top + len(RENDER) * (2 * barh + gap + ggap) + 20
    pw = W - left - 40 - 170
    sx = lambda v: left + 170 + pw * v / 15.0
    s = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" role="img" '
         f'aria-label="{esc(L["title2"])}">', STYLE, f'<rect class="bg" width="{W}" height="{H}" rx="8"/>',
         f'<text class="t1" x="24" y="34" font-size="20" font-weight="600">{esc(L["title2"])}</text>',
         f'<text class="t2" x="24" y="56" font-size="13">{esc(L["sub2"])}</text>',
         '<rect class="s1" x="24" y="68" width="12" height="12" rx="2"/><text class="t2" x="42" y="79" font-size="13">Tlender</text>',
         f'<rect class="s2" x="110" y="68" width="12" height="12" rx="2"/><text class="t2" x="128" y="79" font-size="13">{L["blender"]}</text>']
    y = top
    for key, t, c in RENDER:
        s.append(f'<text class="t1" x="{left}" y="{y+4}" font-size="13" font-weight="600">{esc(L[key])}</text>')
        y += 12
        for cls, lab, v in (("s1", "Tlender", t), ("s2", "Cycles", c)):
            x0, x1 = sx(0), sx(v)
            s.append(f'<text class="t2" x="{x0-10}" y="{y+barh/2+5}" font-size="13" text-anchor="end">{lab}</text>')
            s.append(f'<path class="{cls}" d="M{x0},{y} H{x1-4} a4,4 0 0 1 4,4 V{y+barh-4} a4,4 0 0 1 -4,4 H{x0} Z"/>')
            s.append(f'<text class="t1" x="{x1+8}" y="{y+barh/2+5}" font-size="13">{fmt(v, 2 if v < 10 else 1)} s</text>')
            y += barh + gap
        y += ggap - 12
    s.append('</svg>')
    return "\n".join(s)

for lang, L in T.items():
    open(os.path.join(out, f"speed-vs-blender-{lang}.svg"), "w", encoding="utf-8").write(chart_speed(L))
    open(os.path.join(out, f"render-vs-cycles-{lang}.svg"), "w", encoding="utf-8").write(chart_render(L))
print("ok")
