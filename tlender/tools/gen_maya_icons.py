# Writes the "Maya style" icon pack of the Tlender (plan items MI7 and MI7a): data/interface_profiles/maya/icones/*.svg.
# Every drawing is our own, made here from a few simple shapes (an isometric block, a clay blob, colored axes...) in a
# palette of our own that only follows the general look of that program (colored, soft shading, yellow for the picked
# part). No file, icon, path or color table of any other program was used or traced.
# Run: python tools/gen_maya_icons.py   (rewrites the .svg files; edit the drawings here, not in the .svg)
# UPPER_CASE names replace the program's icon of that name (icons_raster.h); lower_case names are drawings only the
# profile uses (the Shelf's "icones"; the hotbox; the Hypershade tab).
import math
import os
import sys

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'interface_profiles', 'maya', 'icones')

# the palette (ours)
LN = '#1b2430'      # outlines
TOP, LEFT, RIGHT = '#c4dbef', '#8db4d6', '#5b84ab'  # the polygon object's three faces
CLAY, CLAY_D, CLAY_L = '#9fa9b4', '#6f7a86', '#d3d9df'  # the sculpt surface
SEL, SEL_D = '#f5c842', '#c99a1a'   # the picked component
ORANGE, RED, GREEN, BLUE = '#f08a2c', '#e04848', '#6cc04a', '#4a86e0'
TEAL, MAGENTA, WHITE, GREY, DARK = '#39b8c4', '#d65cc8', '#f2f2f2', '#9aa3ad', '#2a2f36'


def f(v):
    s = ('%.2f' % v).rstrip('0').rstrip('.')
    return s if s not in ('-0', '') else '0'


def pts(p):
    return ' '.join('%s,%s' % (f(x), f(y)) for x, y in p)


def poly(p, fill, stroke=LN, sw=1.0, extra=''):
    st = ' stroke="%s" stroke-width="%s" stroke-linejoin="round"' % (stroke, f(sw)) if stroke != 'none' else ''
    return '<polygon points="%s" fill="%s"%s%s/>' % (pts(p), fill, st, extra)


def pline(p, stroke, sw=1.6, extra=''):
    return '<polyline points="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linejoin="round" stroke-linecap="round"%s/>' % (
        pts(p), stroke, f(sw), extra)


def line(x1, y1, x2, y2, stroke, sw=1.6, extra=''):
    return '<line x1="%s" y1="%s" x2="%s" y2="%s" stroke="%s" stroke-width="%s" stroke-linecap="round"%s/>' % (
        f(x1), f(y1), f(x2), f(y2), stroke, f(sw), extra)


def circ(cx, cy, r, fill, stroke=LN, sw=1.0, extra=''):
    st = ' stroke="%s" stroke-width="%s"' % (stroke, f(sw)) if stroke != 'none' else ''
    return '<circle cx="%s" cy="%s" r="%s" fill="%s"%s%s/>' % (f(cx), f(cy), f(r), fill, st, extra)


def ell(cx, cy, rx, ry, fill, stroke=LN, sw=1.0, extra=''):
    st = ' stroke="%s" stroke-width="%s"' % (stroke, f(sw)) if stroke != 'none' else ''
    return '<ellipse cx="%s" cy="%s" rx="%s" ry="%s" fill="%s"%s%s/>' % (f(cx), f(cy), f(rx), f(ry), fill, st, extra)


def rect(x, y, w, h, fill, stroke=LN, sw=1.0, rx=0, extra=''):
    st = ' stroke="%s" stroke-width="%s"' % (stroke, f(sw)) if stroke != 'none' else ''
    r = ' rx="%s"' % f(rx) if rx else ''
    return '<rect x="%s" y="%s" width="%s" height="%s"%s fill="%s"%s%s/>' % (f(x), f(y), f(w), f(h), r, fill, st, extra)


def path(d, fill, stroke=LN, sw=1.0, extra=''):
    st = ' stroke="%s" stroke-width="%s" stroke-linejoin="round" stroke-linecap="round"' % (stroke, f(sw)) if stroke != 'none' else ''
    return '<path d="%s" fill="%s"%s%s/>' % (d, fill, st, extra)


def arrow(x1, y1, x2, y2, color, sw=2.0, head=4.0):
    """A shaft and a filled head pointing at (x2, y2)."""
    dx, dy = x2 - x1, y2 - y1
    l = math.hypot(dx, dy) or 1
    ux, uy = dx / l, dy / l
    bx, by = x2 - ux * head, y2 - uy * head
    px, py = -uy * head * 0.6, ux * head * 0.6
    return line(x1, y1, bx, by, color, sw) + poly([(x2, y2), (bx + px, by + py), (bx - px, by - py)], color, 'none')


def darrow(x1, y1, x2, y2, color, sw=1.8, head=3.6):
    mx, my = (x1 + x2) / 2, (y1 + y2) / 2
    return arrow(mx, my, x1, y1, color, sw, head) + arrow(mx, my, x2, y2, color, sw, head)


# --- the isometric block: corners of a cube of half-width w, height h, centered at (cx, cy) ---
def cube_pts(cx, cy, w=9.0, h=10.0):
    t = w * 0.5
    top = [(cx, cy - h * 0.5 - t), (cx + w, cy - h * 0.5), (cx, cy - h * 0.5 + t), (cx - w, cy - h * 0.5)]
    bl = [(cx - w, cy - h * 0.5), (cx, cy - h * 0.5 + t), (cx, cy + h * 0.5 + t), (cx - w, cy + h * 0.5)]
    br = [(cx, cy - h * 0.5 + t), (cx + w, cy - h * 0.5), (cx + w, cy + h * 0.5), (cx, cy + h * 0.5 + t)]
    return top, bl, br


def cube(cx=16, cy=17, w=10.0, h=11.0, top=TOP, left=LEFT, right=RIGHT):
    t, l, r = cube_pts(cx, cy, w, h)
    return poly(l, left) + poly(r, right) + poly(t, top)


def sphere(cx=16, cy=16, r=11, base=LEFT, light=TOP, dark=RIGHT):
    return (circ(cx, cy, r, base) + ell(cx + r * 0.18, cy + r * 0.25, r * 0.75, r * 0.6, dark, 'none', extra=' opacity="0.55"') +
            ell(cx - r * 0.3, cy - r * 0.35, r * 0.42, r * 0.3, light, 'none') + circ(cx, cy, r, 'none'))


def plane(cx=16, cy=18, w=13, d=6, fill=TOP, grid=True):
    p = [(cx - w, cy), (cx, cy - d), (cx + w, cy), (cx, cy + d)]
    s = poly(p, fill)
    if grid:
        for k in (1, 2):
            a = k / 3.0
            s += line(cx - w + w * a, cy - d * a, cx + w * a, cy + d - d * a, RIGHT, 0.7)
            s += line(cx - w + w * a, cy + d * a, cx + w * a, cy - d + d * a, RIGHT, 0.7)
    return s


def clay(cy=19):
    """The sculpt surface: a soft mound."""
    return (path('M2 %s C6 %s 10 %s 16 %s C22 %s 26 %s 30 %s L30 30 L2 30 Z' % (f(cy + 4), f(cy - 2), f(cy - 4), f(cy - 4), f(cy - 4), f(cy - 2), f(cy + 4)),
                 CLAY) + path('M5 %s C9 %s 13 %s 16 %s' % (f(cy + 1), f(cy - 2.5), f(cy - 3.2), f(cy - 3.2)), 'none', CLAY_L, 1.4))


def brush_ring(cx, cy, r=6, color=WHITE):
    return ell(cx, cy, r, r * 0.45, 'none', color, 1.3) + circ(cx, cy, 1.1, color, 'none')


def face_quad(p, fill=SEL):
    return poly(p, fill, SEL_D, 0.8)


def joint(cx, cy, r=3.2, fill='#7fd0f0'):
    return circ(cx, cy, r, fill, LN, 1.0) + circ(cx - r * 0.3, cy - r * 0.3, r * 0.35, WHITE, 'none')


def bone(x1, y1, x2, y2, fill='#7fd0f0'):
    dx, dy = x2 - x1, y2 - y1
    l = math.hypot(dx, dy) or 1
    nx, ny = -dy / l * 2.6, dx / l * 2.6
    return poly([(x1 + nx, y1 + ny), (x2, y2), (x1 - nx, y1 - ny)], fill, LN, 0.9)


def key_diamond(cx, cy, r=5, fill=RED):
    return poly([(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy)], fill, LN, 1.0)


def cursor_arrow(x, y, s=1.0, fill=WHITE):
    p = [(0, 0), (0, 12), (3.2, 9), (5.4, 13.5), (7.4, 12.6), (5.3, 8.3), (9, 8.3)]
    return poly([(x + a * s, y + b * s) for a, b in p], fill, LN, 1.1)


def curve_s(color=TEAL, sw=2.2):
    return path('M3 25 C8 6 14 6 16 16 S24 26 29 7', 'none', color, sw)


def cvs(points, color=MAGENTA):
    return ''.join(rect(x - 1.6, y - 1.6, 3.2, 3.2, color, LN, 0.6) for x, y in points)


def bulb(cx=16, cy=13, r=7, fill='#ffe066'):
    return (circ(cx, cy, r, fill) + rect(cx - 3.2, cy + r - 1, 6.4, 5, GREY, LN, 0.9, 0.8) + line(cx - 3, cy + r + 1.6, cx + 3, cy + r + 1.6, LN, 0.8) +
            ell(cx - 2.4, cy - 2.6, 2.2, 1.6, WHITE, 'none', extra=' opacity="0.8"'))


def grid_bg():
    return rect(3, 4, 26, 24, '#3a4350', LN, 1.0, 1.5)


def icon(body, title):
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32">\n'
            '  <!-- Tlender, perfil Maya: %s (desenho próprio, tools/gen_maya_icons.py) -->\n  %s\n</svg>\n' % (title, body))


ICONS = {}


def I(name, title, *parts):
    ICONS[name] = icon('\n  '.join(parts), title)


# ---------------------------------------------------------------------------------------------------------------------
# The Tool Box: select, move, rotate, scale, the universal manipulator
I('TOOL_SELECT', 'selecionar', cursor_arrow(9, 4, 1.65))
I('TOOL_MOVE', 'mover', arrow(14, 18, 31, 18, RED, 2.4, 6), arrow(14, 18, 14, 1, GREEN, 2.4, 6), arrow(14, 18, 2, 30, BLUE, 2.4, 6),
  rect(11.5, 15.5, 5, 5, '#f0d040', LN, 0.8))
I('TOOL_ROTATE', 'girar', circ(16, 16, 12.5, 'none', BLUE, 2.2), ell(16, 16, 12.5, 4.5, 'none', GREEN, 2.2), ell(16, 16, 4.5, 12.5, 'none', RED, 2.2),
  circ(16, 16, 2.2, '#f0d040', 'none'))
I('TOOL_SCALE', 'escalar', line(14, 18, 26, 18, RED, 2.4), rect(25, 15, 6, 6, RED, 'none'), line(14, 18, 14, 6, GREEN, 2.4),
  rect(11, 1, 6, 6, GREEN, 'none'), line(14, 18, 6, 26, BLUE, 2.4), rect(1.5, 24.5, 6, 6, BLUE, 'none'), rect(11.5, 15.5, 5, 5, '#f0d040', LN, 0.8))
I('TOOL_TRANSFORM', 'manipulador universal', circ(16, 16, 9, 'none', BLUE, 2), arrow(16, 16, 31.5, 16, RED, 2, 4.5),
  arrow(16, 16, 16, 0.5, GREEN, 2, 4.5), rect(1, 13.5, 5, 5, RED, 'none'), rect(13.5, 26, 5, 5, GREEN, 'none'), rect(14, 14, 4, 4, '#f0d040', LN, 0.8))
I('HAND', 'pegar (mão)', path('M9 30 L8 17 C7 14 9 13 10.5 15 L11.5 17 L11 6 C11 4 14 4 14 6 L14.5 14 L15 4 C15 2 18 2 18 4 L18.5 14 '
                                'L19.5 6 C19.8 4 22.6 4 22.4 6.2 L22 15 L23.4 10 C24 8 26.6 8.6 26 11 L24 22 C23 26 21 28 20 30 Z', '#f2d2b0', LN, 1.0))
I('POSE', 'pose (juntas)', bone(8, 27, 13, 17), bone(13, 17, 22, 12), bone(22, 12, 26, 4), joint(8, 27), joint(13, 17), joint(22, 12),
  joint(26, 4, 2.6))

# --- the modeling tools of the Tool Box (a mesh's Edit Mode) ---
t, l, r = cube_pts(16, 19, 10, 9)
I('TOOL_EXTRUDE', 'extrudar', poly(l, LEFT), poly(r, RIGHT), poly([(p[0], p[1] - 8) for p in t], SEL, SEL_D, 0.8),
  line(6, 10.5, 6, 14.5, SEL_D, 1), line(26, 10.5, 26, 14.5, SEL_D, 1), line(16, 15.5, 16, 19.5, SEL_D, 1), arrow(16, 12, 16, 1.5, ORANGE, 2, 4))
I('MT_EXTRUDE_NORMALS', 'extrudar pelas normais', sphere(16, 19, 9), arrow(16, 11, 16, 1.5, ORANGE, 1.8, 3.6), arrow(9.5, 13, 3, 6.5, ORANGE, 1.8, 3.6),
  arrow(22.5, 13, 29, 6.5, ORANGE, 1.8, 3.6))
I('MT_EXTRUDE_INDIV', 'extrudar individual', plane(16, 23, 14, 6, TOP, False), rect(6, 10, 7, 8, SEL, SEL_D, 0.8), rect(19, 8, 7, 8, SEL, SEL_D, 0.8),
  arrow(9.5, 10, 9.5, 2, ORANGE, 1.6, 3.2), arrow(22.5, 8, 22.5, 1, ORANGE, 1.6, 3.2))
I('MT_EXTRUDE_CURSOR', 'extrudar até o cursor', cube(12, 21, 8, 8), line(12, 13, 23, 7, ORANGE, 1.6), circ(25, 6, 4, 'none', RED, 1.4), line(25, 1, 25, 11, LN, 0.9), line(20, 6, 30, 6, LN, 0.9))
I('HS_INSET', 'inset', poly([(3, 16), (16, 8), (29, 16), (16, 24)], TOP), poly([(9, 16), (16, 12), (23, 16), (16, 20)], SEL, SEL_D, 0.8),
  line(3, 16, 9, 16, SEL_D, 0.9), line(16, 8, 16, 12, SEL_D, 0.9), line(29, 16, 23, 16, SEL_D, 0.9), line(16, 24, 16, 20, SEL_D, 0.9))
I('HS_BEVEL', 'chanfrar', poly([(4, 13), (13, 8), (13, 26), (4, 30)], LEFT), poly([(19, 11), (28, 15), (28, 30), (19, 26)], RIGHT),
  poly([(4, 13), (13, 8), (19, 11), (13, 13.5)], TOP), poly([(13, 8), (22, 4), (28, 9), (19, 11)], TOP),
  poly([(13, 13.5), (19, 11), (19, 26), (13, 26)], SEL, SEL_D, 0.8))
I('HS_LOOPCUT', 'corte de loop', cube(16, 18, 11, 12), pline([(5, 15.5), (16, 21), (27, 15.5)], ORANGE, 2.2), line(16, 10, 27, 15.5, ORANGE, 1.2),
  line(5, 15.5, 16, 10, ORANGE, 1.2))
I('MT_OFFSET_LOOP', 'loop deslocado', cube(16, 18, 11, 12), pline([(5, 13), (16, 18.5), (27, 13)], ORANGE, 1.8), pline([(5, 19), (16, 24.5), (27, 19)], ORANGE, 1.8),
  darrow(16, 13, 16, 30, WHITE, 1.2, 2.6))
I('HS_KNIFE', 'faca (Multi-Cut)', poly([(2, 24), (16, 17), (30, 24), (16, 31)], TOP), pline([(7, 24.5), (16, 22), (24, 26)], ORANGE, 1.8),
  poly([(14, 19), (27, 3), (30, 5.5), (17.5, 21)], '#dfe6ee', LN, 1.0), rect(25.5, 1.5, 5, 6, DARK, LN, 0.8, 1))
I('HS_BISECT', 'bisseção', cube(16, 19, 10, 10), poly([(2, 14), (20, 6), (30, 14), (12, 22)], '#ff7a7a', RED, 1.0, ' opacity="0.65"'), line(6, 18, 26, 18, RED, 1.6))
I('MT_POLYBUILD', 'Poly Build', poly([(4, 24), (10, 10), (20, 12), (17, 26)], TOP), poly([(20, 12), (28, 18), (17, 26)], SEL, SEL_D, 0.8),
  circ(28, 18, 2.2, ORANGE, LN, 0.8), line(25, 4, 25, 10, GREEN, 2), line(22, 7, 28, 7, GREEN, 2))
I('HS_SPIN', 'spin', *[poly([(16 + 13 * math.cos(a), 18 + 13 * math.sin(a)), (16 + 13 * math.cos(a + 0.45), 18 + 13 * math.sin(a + 0.45)),
                              (16 + 7 * math.cos(a + 0.45), 18 + 7 * math.sin(a + 0.45)), (16 + 7 * math.cos(a), 18 + 7 * math.sin(a))],
                             SEL if k == 3 else TOP, LN, 0.8) for k, a in enumerate([math.pi * 0.95, math.pi * 1.2, math.pi * 1.45, math.pi * 1.7])],
  circ(16, 18, 1.8, RED, 'none'))
I('MT_SMOOTH', 'suavizar', pline([(3, 14), (7, 8), (11, 18), (15, 9), (19, 17), (23, 10), (29, 14)], GREY, 1.2),
  path('M3 24 C9 18 13 18 16 21 S24 25 29 20', 'none', TEAL, 2.4), arrow(16, 15, 16, 19.5, WHITE, 1.2, 2.4))
I('MT_RANDOMIZE', 'aleatorizar', plane(16, 21, 13, 7, TOP, True), *[circ(x, y, 1.6, SEL, LN, 0.6) for x, y in [(8, 17), (13, 23), (20, 15), (24, 22), (16, 19), (11, 13)]],
  line(20, 15, 22, 9, ORANGE, 1.2), line(11, 13, 9, 7, ORANGE, 1.2))
I('HS_SLIDE', 'deslizar arestas', poly([(3, 22), (16, 15), (29, 22), (16, 29)], TOP), line(9.5, 18.5, 22.5, 25.5, ORANGE, 2.4),
  darrow(8, 9, 24, 17, WHITE, 1.4, 3))
I('MT_VERT_SLIDE', 'deslizar vértice', pline([(3, 26), (16, 18), (29, 26)], LN, 1.2), line(16, 18, 16, 5, LN, 1.2), circ(16, 18, 2.6, SEL, LN, 0.8),
  darrow(7, 21, 25, 21, WHITE, 1.2, 2.6))
I('HS_SHRINK', 'encolher e inflar', sphere(16, 17, 8), arrow(16, 8, 16, 1.5, ORANGE, 1.6, 3.2), arrow(16, 26, 16, 31, ORANGE, 1.6, 3.2),
  arrow(7.5, 17, 1.5, 17, ORANGE, 1.6, 3.2), arrow(24.5, 17, 30.5, 17, ORANGE, 1.6, 3.2))
I('MT_PUSH_PULL', 'empurrar e puxar', poly([(3, 22), (16, 15), (29, 22), (16, 29)], TOP), poly([(9, 22), (16, 18.5), (23, 22), (16, 25.5)], SEL, SEL_D, 0.8),
  darrow(16, 3, 16, 17, ORANGE, 1.6, 3.2))
I('MT_SHEAR', 'cisalhar', poly([(5, 26), (11, 8), (27, 8), (21, 26)], TOP), darrow(12, 4, 26, 4, ORANGE, 1.6, 3), darrow(6, 30, 20, 30, ORANGE, 1.6, 3))
I('MT_TO_SPHERE', 'para esfera', cube(11, 18, 7, 8), arrow(19, 17, 22, 17, WHITE, 1.4, 2.6), sphere(26.5, 17, 5))
I('HS_RIP', 'rasgar região', poly([(2, 18), (12, 12), (14, 22), (4, 28)], TOP), poly([(18, 10), (29, 15), (27, 25), (16, 20)], SEL, SEL_D, 0.8),
  arrow(15, 16, 20, 7, ORANGE, 1.4, 2.8))
I('MT_RIP_EDGE', 'rasgar aresta', pline([(3, 26), (14, 16), (29, 26)], LN, 1.2), pline([(14, 16), (20, 6)], ORANGE, 2.2), circ(20, 6, 2.2, SEL, LN, 0.7),
  circ(14, 16, 2, TOP, LN, 0.7))
# the modeling review's new tools (MR-C cuts and topology, MR-D chamfers and deformation)
I('MT_MULTICUT', 'Multi-Cut', poly([(2, 22), (16, 15), (30, 22), (16, 29)], TOP),
  pline([(6, 20), (14, 23), (22, 20), (26, 24)], ORANGE, 1.8), *[circ(x, y, 1.8, SEL, LN, 0.7) for x, y in [(6, 20), (14, 23), (22, 20), (26, 24)]],
  line(16, 3, 16, 12, WHITE, 1.2), line(11.5, 7.5, 20.5, 7.5, WHITE, 1.2))
I('MT_CONNECT', 'Connect', poly([(3, 21), (16, 14), (29, 21), (16, 28)], TOP), line(9.5, 17.5, 22.5, 24.5, LN, 1.0),
  line(9.5, 24.5, 22.5, 17.5, ORANGE, 2.2), circ(9.5, 24.5, 1.9, SEL, LN, 0.7), circ(22.5, 17.5, 1.9, SEL, LN, 0.7))
I('MT_SMART_EXTRUDE', 'Smart Extrude', cube(10, 20, 7, 8), rect(18, 6, 11, 22, '#ff7a7a', RED, 1.0, 0, ' opacity="0.6"'),
  arrow(13, 14, 22, 10, ORANGE, 1.8, 3.2), poly([(18, 11), (22, 9), (22, 15), (18, 17)], SEL, SEL_D, 0.7))
I('MT_CLOSE_HOLE', 'fechar furo', poly([(2, 20), (16, 12), (30, 20), (16, 28)], TOP),
  poly([(9, 20), (16, 16), (23, 20), (16, 24)], SEL, ORANGE, 1.4), cursor_arrow(19, 17, 0.9))
I('MT_STITCH', 'costurar bordas', poly([(2, 6), (12, 6), (12, 26), (2, 26)], LEFT), poly([(20, 6), (30, 6), (30, 26), (20, 26)], RIGHT),
  *[line(12, y, 20, y + 2, ORANGE, 1.6) for y in (8, 14, 20)], *[circ(12, y, 1.4, SEL, LN, 0.6) for y in (8, 14, 20)])
I('MT_TARGET_WELD', 'solda no alvo', pline([(3, 27), (10, 20), (24, 22), (29, 9)], LN, 1.2), circ(10, 20, 2.2, TOP, LN, 0.8),
  arrow(11.5, 18.5, 21.5, 12.5, ORANGE, 1.6, 3), circ(24, 11, 3.2, 'none', RED, 1.4), circ(24, 11, 1.6, SEL, LN, 0.6))
I('MT_PRESS_PULL', 'Press Pull', cube(16, 21, 10, 8), poly([(6, 15.5), (16, 10.5), (26, 15.5), (16, 20.5)], SEL, SEL_D, 0.8),
  darrow(16, 1.5, 16, 14, ORANGE, 1.8, 3.2))
I('MT_FILLET', 'mudar bevel (chanfro / filete)', path('M4 28 L4 16 Q4 6 14 6 L28 6', 'none', TEAL, 2.4), line(4, 16, 14, 6, ORANGE, 1.6),
  darrow(8, 19, 18, 9, WHITE, 1.1, 2.4))
I('MT_FALLOFF_LINEAR', 'falloff linear', *[rect(3 + 5.2 * k, 9, 5.2, 14, SEL, 'none', 0, 0, ' opacity="%.2f"' % (1.0 - 0.18 * k)) for k in range(5)],
  rect(3, 9, 26, 14, 'none', LN, 1.0), arrow(4, 27, 28, 27, ORANGE, 1.6, 3))
I('MT_TWIST', 'twist (torcer)', poly([(9, 28), (23, 28), (21, 4), (11, 4)], TOP),
  path('M9 22 Q16 26 23 19', 'none', ORANGE, 1.6), path('M10 15 Q16 19 22 12', 'none', ORANGE, 1.6), path('M10.5 8 Q16 11 21.5 6', 'none', ORANGE, 1.6),
  arrow(25, 10, 28, 5, WHITE, 1.2, 2.4))
I('MT_TAPER', 'taper (afunilar)', poly([(4, 28), (28, 28), (21, 4), (11, 4)], TOP), arrow(4, 16, 9, 16, ORANGE, 1.6, 3),
  arrow(28, 16, 23, 16, ORANGE, 1.6, 3))

# --- the sculpt brushes (the Tool Box in Sculpt Mode): a clay mound and the brush's mark ---
def SC(name, title, *mark):
    I(name, title, clay(), *mark)


SC('SC_DRAW', 'desenhar', path('M5 17 C10 10 16 11 19 13 S25 13 28 9', 'none', WHITE, 2.4), path('M5 19 C10 12 16 13 19 15 S25 15 28 11', 'none', CLAY_D, 1))
SC('SC_DRAW_SHARP', 'desenhar fino', pline([(5, 16), (12, 11), (19, 15), (27, 8)], WHITE, 1.4), pline([(5, 17.5), (12, 12.5), (19, 16.5), (27, 9.5)], DARK, 0.8))
SC('SC_CLAY', 'argila', ell(16, 14.5, 9, 3.2, CLAY_L, CLAY_D, 1.0))
SC('SC_CLAY_STRIPS', 'tiras de argila', *[rect(5 + k * 6, 11 - k * 1.5, 5, 4, CLAY_L, CLAY_D, 0.9, 1) for k in range(4)])
SC('SC_CLAY_THUMB', 'argila com o polegar', path('M8 15 C10 9 22 9 24 14 C20 12 13 12 8 15 Z', CLAY_L, CLAY_D, 1.0), ell(18, 7, 3, 4, '#f2d2b0', LN, 0.9))
SC('SC_LAYER', 'camada', path('M7 16 L10 11 L22 11 L25 16 Z', CLAY_L, CLAY_D, 1.0), line(10, 11, 22, 11, WHITE, 1.2))
SC('SC_INFLATE', 'inflar', circ(16, 14, 5.5, CLAY_L, CLAY_D, 1.0), arrow(16, 8, 16, 2, ORANGE, 1.4, 2.8), arrow(10, 12, 4, 9, ORANGE, 1.4, 2.8),
   arrow(22, 12, 28, 9, ORANGE, 1.4, 2.8))
SC('SC_BLOB', 'bolha', circ(16, 12, 5, CLAY_L, CLAY_D, 1.0), ell(14.5, 10.5, 1.8, 1.2, WHITE, 'none'))
SC('SC_CREASE', 'vinco', path('M5 14 L16 18 L27 14', 'none', DARK, 2.0), path('M5 12 L16 16 L27 12', 'none', CLAY_L, 1.0))
SC('SC_SMOOTH', 'suavizar', path('M4 13 C9 9 13 9 16 12 S23 15 28 11', 'none', WHITE, 1.8), pline([(4, 9), (8, 5), (12, 9), (16, 5), (20, 9), (24, 5), (28, 9)], GREY, 1))
SC('SC_FLATTEN', 'achatar', line(5, 14, 27, 14, WHITE, 2.0), darrow(16, 4, 16, 12, ORANGE, 1.2, 2.4))
SC('SC_FILL', 'preencher', path('M7 15 C10 20 22 20 25 15', CLAY_L, CLAY_D, 1.0), arrow(16, 6, 16, 14, ORANGE, 1.4, 2.8))
SC('SC_SCRAPE', 'raspar', line(5, 16, 26, 10, WHITE, 1.8), poly([(18, 3), (28, 5), (26, 10), (16, 8)], '#dfe6ee', LN, 0.9))
SC('SC_MULTIPLANE', 'raspar em dois planos', pline([(4, 16), (16, 8), (28, 16)], WHITE, 2.0), line(16, 8, 16, 13, CLAY_D, 1))
SC('SC_PINCH', 'beliscar', line(16, 9, 16, 17, WHITE, 1.6), arrow(5, 13, 13, 13, ORANGE, 1.4, 2.8), arrow(27, 13, 19, 13, ORANGE, 1.4, 2.8))
SC('SC_ELASTIC', 'deformar elástico', circ(16, 13, 3, 'none', WHITE, 1.2), circ(16, 13, 6, 'none', WHITE, 0.9, ' opacity="0.7"'),
   circ(16, 13, 9, 'none', WHITE, 0.7, ' opacity="0.45"'), arrow(16, 13, 22, 4, ORANGE, 1.4, 2.8))
SC('SC_SNAKE_HOOK', 'gancho', path('M12 15 C10 9 14 5 20 5 C24 5 26 8 24 10', 'none', CLAY_L, 3.4), path('M12 15 C10 9 14 5 20 5 C24 5 26 8 24 10', 'none', CLAY_D, 0.8))
SC('SC_THUMB', 'polegar', ell(16, 14.5, 7, 2.6, CLAY_D, 'none'), ell(18, 7.5, 3.4, 4.5, '#f2d2b0', LN, 0.9))
SC('SC_NUDGE', 'empurrar', path('M8 15 C12 12 18 12 22 13', 'none', WHITE, 1.6), arrow(9, 9, 22, 9, ORANGE, 1.6, 3))
SC('SC_SLIDE_RELAX', 'deslizar e relaxar', *[circ(x, 14, 1.4, WHITE, 'none') for x in (8, 12, 16, 20, 24)], darrow(6, 8, 26, 8, ORANGE, 1.2, 2.4))
SC('SC_BOUNDARY', 'borda', path('M2 23 C6 17 10 15 16 15 C22 15 26 17 30 23', 'none', ORANGE, 2.2), arrow(16, 13, 16, 5, WHITE, 1.4, 2.6))
SC('SC_CLOTH', 'tecido', path('M6 9 C9 13 11 13 13 9 C15 13 17 13 19 9 C21 13 23 13 26 9 L25 17 L7 17 Z', '#e8a0c8', LN, 0.9))
SC('SC_SIMPLIFY', 'simplificar', poly([(6, 16), (12, 9), (18, 16)], 'none', WHITE, 1.1), poly([(12, 9), (18, 16), (24, 9)], 'none', WHITE, 1.1),
   poly([(18, 16), (24, 9), (28, 16)], 'none', WHITE, 1.1))
SC('SC_MASK', 'máscara', path('M8 15 C8 9 14 8 17 10 C21 7 26 10 24 14 C26 17 20 19 16 17 C12 19 8 18 8 15 Z', DARK, LN, 0.8, ' opacity="0.85"'))
SC('SC_FACE_SETS', 'conjuntos de faces', poly([(4, 18), (10, 13), (16, 16), (12, 22)], '#e05a9a', LN, 0.7), poly([(16, 16), (22, 11), (28, 16), (22, 21)], '#5ab8e0', LN, 0.7),
   poly([(10, 13), (16, 9), (22, 11), (16, 16)], '#9ad05a', LN, 0.7))
SC('SC_DISP_ERASER', 'apagar deslocamento', rect(10, 6, 12, 7, '#f29ab0', LN, 0.9, 1.5), rect(10, 10, 12, 3, WHITE, LN, 0.6))
SC('SC_DISP_SMEAR', 'espalhar deslocamento', path('M6 14 C10 11 14 15 18 12 S24 11 27 13', 'none', WHITE, 1.8), path('M6 10 C10 7 14 11 18 8', 'none', WHITE, 1, ' opacity="0.6"'))
SC('SC_TOPOLOGY', 'topologia', pline([(5, 14), (11, 9), (17, 14), (23, 9), (28, 14)], WHITE, 1.2), line(11, 9, 11, 16, WHITE, 1), line(23, 9, 23, 16, WHITE, 1),
   circ(17, 14, 1.6, ORANGE, 'none'))
SC('SC_FILTER', 'filtro da malha', path('M5 6 L27 6 L19 15 L19 22 L13 25 L13 15 Z', '#dfe6ee', LN, 1.0))
I('SC_SCULPT', 'esculpir', clay(), path('M7 16 C12 10 19 10 25 14', 'none', WHITE, 2.2), poly([(22, 3), (28, 9), (17, 16), (15, 14)], '#e0c070', LN, 0.9))
I('SC_BOX', 'máscara em caixa', clay(), rect(7, 5, 18, 12, '#ffffff', ORANGE, 1.4, 0, ' fill-opacity="0.15"'))
I('SC_LASSO', 'máscara em laço', clay(), path('M8 12 C6 5 18 2 24 6 C29 10 24 17 16 16 C12 16 10 18 11 22', 'none', ORANGE, 1.6))
I('SC_HIDE', 'ocultar', clay(), path('M5 11 C10 5 22 5 27 11 C22 17 10 17 5 11 Z', WHITE, LN, 1.0), circ(16, 11, 3, DARK, 'none'),
  line(6, 18, 26, 4, RED, 2))
I('SC_TRIM', 'recorte', clay(), rect(8, 8, 16, 10, DARK, ORANGE, 1.2, 0, ' fill-opacity="0.6"'), line(4, 6, 12, 12, '#dfe6ee', 2))
I('SC_LINE', 'projeção em linha', clay(), line(3, 13, 29, 13, ORANGE, 1.8), arrow(16, 4, 16, 11, WHITE, 1.2, 2.4))

# --- texture paint (the Tool Box in Texture Paint) ---
def TP(name, title, *mark):
    I(name, title, sphere(15, 18, 11, '#c9a77c', '#efd7b2', '#8e6e4a'), *mark)


TP('TP_PAINT', 'pintar', path('M7 22 C11 18 15 21 19 17', 'none', RED, 3), poly([(18, 14), (27, 3), (30, 6), (21, 17)], '#e0c070', LN, 0.9))
TP('TP_ERASER', 'apagar', rect(14, 6, 14, 8, '#f29ab0', LN, 0.9, 1.5), rect(14, 11, 14, 3, WHITE, LN, 0.6))
TP('TP_PROJECTION', 'projeção', rect(18, 2, 12, 10, '#5ab8e0', LN, 0.9), line(18, 12, 10, 20, WHITE, 1, ' opacity="0.8"'), line(30, 12, 22, 24, WHITE, 1, ' opacity="0.8"'))
TP('TP_POLYFILL', 'preencher polígonos', poly([(8, 16), (16, 11), (22, 17), (14, 24)], RED, LN, 0.9))
TP('TP_SMUDGE', 'borrar', path('M6 18 C10 14 14 20 19 16 C23 13 26 16 28 14', 'none', RED, 2.6, ' opacity="0.7"'), ell(22, 8, 3, 4, '#f2d2b0', LN, 0.9))
TP('TP_CLONE', 'clonar', circ(10, 14, 3.5, 'none', WHITE, 1.2), circ(21, 22, 3.5, RED, WHITE, 1.2), arrow(13, 16, 18, 20, WHITE, 1.2, 2.4))
TP('TP_PICKER', 'conta-gotas', poly([(17, 15), (26, 6), (29, 9), (20, 18)], '#dfe6ee', LN, 0.9), line(17, 15, 10, 22, LN, 1.6), circ(9, 23, 2, RED, 'none'))

# ---------------------------------------------------------------------------------------------------------------------
# The Shelf: the primitives (also the Create menu and the marking menu)
I('PRIM_CUBE', 'cubo poligonal', cube(16, 17, 11, 12))
I('PRIM_UVSPHERE', 'esfera poligonal', sphere(16, 16, 12), ell(16, 16, 12, 4, 'none', RIGHT, 0.7), ell(16, 16, 5, 12, 'none', RIGHT, 0.7))
I('PRIM_ICOSPHERE', 'icoesfera', sphere(16, 16, 12), poly([(16, 6), (25, 12), (21, 23), (11, 23), (7, 12)], 'none', RIGHT, 0.8))
I('PRIM_CYLINDER', 'cilindro poligonal', path('M5 8 L5 24 C5 30 27 30 27 24 L27 8 Z', LEFT),
  ell(16, 8, 11, 4.5, TOP), path('M18 12.4 L18 28.8 C22 28.6 27 27 27 24 L27 8 C27 10.5 23 12.2 18 12.4 Z', RIGHT, 'none'),
  path('M5 8 L5 24 C5 30 27 30 27 24 L27 8', 'none'))
I('PRIM_CONE', 'cone poligonal', path('M16 3 L5 24 C5 30 27 30 27 24 Z', LEFT), path('M16 3 L27 24 C27 27 23 28.8 18 29 Z', RIGHT, 'none'),
  path('M16 3 L5 24 C5 30 27 30 27 24 Z', 'none'))
I('PRIM_TORUS', 'toro poligonal', ell(16, 17, 13, 8, LEFT), ell(16, 15.5, 6, 3, '#3a4350'), ell(12, 13, 5, 2, TOP, 'none', extra=' opacity="0.8"'),
  ell(16, 17, 13, 8, 'none'))
I('PRIM_PLANE', 'plano poligonal', plane(16, 17, 14, 8))

# the program's icons the Shelf uses (and that show elsewhere in the Maya profile)
I('MERGE', 'mesclar', circ(7, 9, 2.4, SEL, LN, 0.8), circ(25, 9, 2.4, SEL, LN, 0.8), circ(16, 26, 2.4, SEL, LN, 0.8), arrow(8.5, 11, 14, 17, ORANGE, 1.4, 2.8),
  arrow(23.5, 11, 18, 17, ORANGE, 1.4, 2.8), arrow(16, 24, 16, 21, ORANGE, 1.4, 2.4), circ(16, 18.5, 3, ORANGE, LN, 0.9))
I('CURVE', 'curvas', curve_s(), cvs([(3, 25), (8, 6), (16, 16), (24, 26), (29, 7)]))
I('EDITOR_IMAGE', 'editor de UV e imagem', grid_bg(), line(12, 4, 12, 28, '#56606e', 0.8), line(20, 4, 20, 28, '#56606e', 0.8), line(3, 12, 29, 12, '#56606e', 0.8),
  line(3, 20, 29, 20, '#56606e', 0.8), poly([(8, 22), (14, 9), (24, 14), (21, 25)], '#8de08d', '#3fa03f', 1.2, ' fill-opacity="0.45"'))
I('ARMATURE', 'esqueleto', bone(7, 26, 16, 16), bone(16, 16, 25, 7), joint(7, 26), joint(16, 16), joint(25, 7))
I('MIRROR_X', 'espelhar', line(16, 2, 16, 30, WHITE, 1.2), bone(5, 26, 12, 10), joint(5, 26, 2.6), joint(12, 10, 2.6), bone(27, 26, 20, 10, '#b0e4f8'),
  joint(27, 26, 2.6, '#b0e4f8'), joint(20, 10, 2.6, '#b0e4f8'))
I('PLAY', 'tocar', poly([(9, 5), (26, 16), (9, 27)], GREEN, LN, 1.2))
I('EDITOR_GRAPH', 'Graph Editor', grid_bg(), path('M5 24 C10 24 11 9 16 9 S22 24 27 24', 'none', TEAL, 2), circ(16, 9, 2, SEL, LN, 0.7),
  line(11, 9, 21, 9, WHITE, 0.9), circ(5, 24, 1.6, SEL, LN, 0.6), circ(27, 24, 1.6, SEL, LN, 0.6))
I('EDITOR_DOPESHEET', 'Dope Sheet', grid_bg(), line(3, 11, 29, 11, '#56606e', 0.8), line(3, 18, 29, 18, '#56606e', 0.8), key_diamond(9, 8, 2.6),
  key_diamond(20, 8, 2.6), key_diamond(14, 15, 2.6), key_diamond(24, 15, 2.6), key_diamond(9, 22, 2.6), key_diamond(20, 22, 2.6))
I('RENDER', 'renderizar o quadro', rect(4, 11, 24, 16, '#4c5664', LN, 1.0, 1.5), poly([(4, 11), (6, 5), (28, 5), (28, 11)], DARK),
  *[line(8 + 5 * k, 5, 11 + 5 * k, 11, WHITE, 1.4) for k in range(4)], circ(16, 19, 4, TEAL, LN, 0.9))
I('FILM', 'renderizar a animação', rect(5, 4, 22, 24, DARK, LN, 1.0, 1), *[rect(6.5, 6 + 5 * k, 3, 3, WHITE, 'none') for k in range(4)],
  *[rect(22.5, 6 + 5 * k, 3, 3, WHITE, 'none') for k in range(4)], rect(11, 7, 10, 7, TEAL, 'none'), rect(11, 17, 10, 7, TEAL, 'none', extra=' opacity="0.6"'))
I('LIGHT', 'luzes', bulb())
I('EDITOR_NODE', 'editor de materiais', rect(3, 4, 11, 9, '#5ab8e0', LN, 1, 1.5), rect(18, 18, 11, 9, '#e05a9a', LN, 1, 1.5),
  path('M14 8.5 C20 8.5 12 22.5 18 22.5', 'none', SEL, 1.8), circ(14, 8.5, 1.6, SEL, LN, 0.6), circ(18, 22.5, 1.6, SEL, LN, 0.6))
I('SHADING_RENDERED', 'vista renderizada', sphere(16, 16, 11, '#c86c3c', '#ffd0a0', '#7a3418'), circ(12, 11, 2.2, WHITE, 'none'))
I('PARTICLES', 'nParticles', *[circ(x, y, r, '#7fd0f0', LN, 0.7) for x, y, r in [(9, 22, 3), (16, 14, 3.4), (23, 22, 2.6), (22, 8, 2.2), (10, 9, 2), (26, 15, 1.8)]])
I('HAIR', 'nHair', path('M8 28 C6 20 12 14 9 4', 'none', '#e0c070', 1.8), path('M16 28 C14 18 20 14 17 3', 'none', '#e0c070', 1.8),
  path('M24 28 C22 20 28 14 25 5', 'none', '#e0c070', 1.8), rect(4, 26, 24, 3, CLAY, LN, 0.8))
I('FORCE_FIELD', 'campos', circ(16, 16, 3, '#d0d6dc', LN, 0.9), circ(16, 16, 8, 'none', '#8ec8f0', 1.2), circ(16, 16, 13, 'none', '#8ec8f0', 1.0, ' opacity="0.6"'),
  arrow(16, 16, 27, 5, ORANGE, 1.4, 3))
I('PHYSICS', 'efeitos', path('M16 3 C21 10 26 13 25 20 C24 27 18 29 16 29 C12 29 7 26 7 20 C7 14 12 12 12 7 C15 10 15 13 16 14 C17 10 17 6 16 3 Z',
                              '#f08a2c', LN, 1.0), path('M16 29 C12 29 11 25 12 22 C13 19 15 19 16 16 C18 20 21 21 20 25 C19 28 17 29 16 29 Z', '#ffe066', 'none'))

# the Shelf's drawings of its own (lower case: only the profile uses them, through the Shelf's "icones")
I('poly_combine', 'combinar', cube(11, 19, 7, 8), cube(21, 15, 7, 8), arrow(16, 30, 16, 26, ORANGE, 1.4, 2.6))
I('poly_separate', 'separar', cube(9, 20, 6, 7), cube(23, 13, 6, 7), darrow(13, 14, 19, 19, ORANGE, 1.2, 2.4))
I('bool_union', 'união', circ(12, 16, 8, LEFT), circ(20, 16, 8, LEFT), path('M16 9.1 C18 10.5 18 21.5 16 22.9', 'none', LEFT, 2.2), circ(12, 16, 8, 'none', LN, 0.9))
I('bool_difference', 'diferença', circ(12, 16, 9, LEFT), circ(21, 16, 8, '#3a4350', LN, 0.9),
  circ(12, 16, 9, 'none'))
I('target_weld', 'soldar no alvo', pline([(4, 26), (12, 12), (26, 8)], LN, 1.2), circ(12, 12, 2.4, SEL, LN, 0.8), circ(26, 8, 2.4, ORANGE, LN, 0.8),
  arrow(13, 11, 23, 8.6, ORANGE, 1.2, 2.4), circ(26, 8, 4.5, 'none', RED, 1))
I('curve_cyclic', 'fechar a curva', path('M6 16 C6 6 26 6 26 16 C26 26 6 26 6 16 Z', 'none', TEAL, 2.2), cvs([(6, 16), (16, 8.5), (26, 16), (16, 23.5)]))
I('curve_segment', 'ligar pontos da curva', path('M3 22 C7 10 11 10 13 16', 'none', TEAL, 2), path('M19 16 C21 22 25 22 29 10', 'none', TEAL, 2),
  line(13, 16, 19, 16, ORANGE, 1.8), cvs([(13, 16), (19, 16)]))
I('curve_handles', 'alças da curva', path('M3 24 C10 8 22 8 29 24', 'none', TEAL, 2), line(6, 10, 26, 10, WHITE, 1.1), circ(16, 12, 2.4, MAGENTA, LN, 0.7),
  circ(6, 10, 1.8, SEL, LN, 0.6), circ(26, 10, 1.8, SEL, LN, 0.6))
I('uv_menu', 'UV', grid_bg(), poly([(7, 24), (11, 8), (25, 8), (21, 24)], '#8de08d', '#3fa03f', 1.2, ' fill-opacity="0.45"'), circ(11, 8, 1.6, SEL, LN, 0.5),
  circ(25, 8, 1.6, SEL, LN, 0.5), circ(7, 24, 1.6, SEL, LN, 0.5), circ(21, 24, 1.6, SEL, LN, 0.5))
I('bone_parent', 'pai da junta', bone(7, 26, 16, 16), joint(7, 26), joint(16, 16), joint(26, 7, 2.6, SEL), line(18, 14, 24, 9, ORANGE, 1.6))
I('bone_unparent', 'tirar o pai da junta', bone(7, 26, 16, 16), joint(7, 26), joint(16, 16), joint(26, 7, 2.6, SEL), line(18, 8, 24, 14, RED, 1.8), line(18, 14, 24, 8, RED, 1.8))
I('symmetrize', 'simetrizar', line(16, 2, 16, 30, WHITE, 1.2),
  bone(5, 26, 12, 10), joint(5, 26, 2.6), joint(12, 10, 2.6), bone(27, 26, 20, 10), joint(27, 26, 2.6), joint(20, 10, 2.6), arrow(9, 4, 23, 4, ORANGE, 1.4, 2.8))
I('parent', 'definir pai', cube(10, 22, 6, 6), sphere(23, 9, 6), arrow(13, 16, 19, 12, ORANGE, 1.6, 3))
I('set_key', 'pôr key', key_diamond(16, 16, 10), line(16, 9, 16, 23, WHITE, 1.6), line(9, 16, 23, 16, WHITE, 1.6))
I('key_translate', 'key de translação', key_diamond(11, 21, 7), arrow(18, 14, 30, 14, RED, 1.8, 3.6), arrow(18, 14, 18, 2, GREEN, 1.8, 3.6))
I('key_rotate', 'key de rotação', key_diamond(11, 21, 7), circ(22, 10, 7, 'none', BLUE, 1.6), ell(22, 10, 7, 2.6, 'none', GREEN, 1.4))
I('key_scale', 'key de escala', key_diamond(11, 21, 7), line(18, 14, 27, 14, RED, 1.8), rect(26, 11.5, 5, 5, RED, 'none'), line(18, 14, 18, 5, GREEN, 1.8),
  rect(15.5, 1, 5, 5, GREEN, 'none'))
I('key_selected', 'key nos canais escolhidos', rect(3, 4, 18, 24, '#3a4350', LN, 1, 1), rect(5, 7, 14, 4, SEL, 'none'), rect(5, 13, 14, 4, '#56606e', 'none'),
  rect(5, 19, 14, 4, SEL, 'none'), key_diamond(25, 16, 6))
I('key_delete', 'tirar key', key_diamond(14, 17, 10), line(22, 4, 30, 12, RED, 2.2), line(30, 4, 22, 12, RED, 2.2))
I('render_view', 'janela de render', rect(3, 5, 26, 20, '#4c5664', LN, 1, 1.5), rect(3, 5, 26, 4, DARK, LN, 1), sphere(16, 17, 6, '#c86c3c', '#ffd0a0', '#7a3418'),
  rect(9, 26, 14, 3, GREY, LN, 0.8))

# the Hypershade's create buttons (MI19): a shading ball per type, from matte to shiny
I('mat_standard', 'Standard Surface', circ(16, 16, 12, '#9aa6b2'), ell(19, 20, 9, 7, '#5f6b77', 'none', extra=' opacity="0.6"'),
  ell(11.5, 11, 4.5, 3.2, '#e6edf3', 'none', extra=' opacity="0.8"'), circ(16, 16, 12, 'none'))
I('mat_lambert', 'Lambert', circ(16, 16, 12, '#8e8e8e'), ell(19.5, 20.5, 9.5, 8, '#555555', 'none', extra=' opacity="0.7"'),
  ell(12, 12, 6, 5, '#b4b4b4', 'none', extra=' opacity="0.6"'), circ(16, 16, 12, 'none'))
I('mat_blinn', 'Blinn', circ(16, 16, 12, '#6f86c8'), ell(19.5, 20.5, 9, 7.5, '#3a4f8c', 'none', extra=' opacity="0.7"'),
  ell(11.5, 11, 3.6, 2.6, '#ffffff', 'none', extra=' opacity="0.85"'), circ(16, 16, 12, 'none'))
I('mat_phong', 'Phong', circ(16, 16, 12, '#c86f6f'), ell(19.5, 20.5, 9, 7.5, '#8c3a3a', 'none', extra=' opacity="0.7"'),
  circ(11, 10.5, 1.9, '#ffffff', 'none'), circ(16, 16, 12, 'none'))


def main():
    os.makedirs(OUT, exist_ok=True)
    keep = set(n + '.svg' for n in ICONS)
    for fn in os.listdir(OUT):
        if fn.endswith('.svg') and fn not in keep:
            os.remove(os.path.join(OUT, fn))
    for name, text in sorted(ICONS.items()):
        with open(os.path.join(OUT, name + '.svg'), 'w', encoding='utf-8', newline='\n') as fh:
            fh.write(text)
    print('%d desenhos em %s' % (len(ICONS), os.path.normpath(OUT)))


if __name__ == '__main__':
    sys.exit(main())
