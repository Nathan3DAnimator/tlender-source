import math
# Generates the interpolation curves of the animation icons (MR-A): python tlender/tools/gen_anim_icons.py, then paste the
# output over the "Interpolations" block at the end of src/icons_animation.inc. Each curve is the real easing function.
X0, X1, Y0, Y1 = 2.0, 14.0, 13.0, 3.0  # plot box: value 0 at Y0, 1 at Y1


def f2(v):
    return ('%.2f' % v).rstrip('0').rstrip('.') + ('' if '.' in ('%.2f' % v).rstrip('0').rstrip('.') else '.0') + 'f'


def pl(pts):
    out = []
    for i in range(0, len(pts), 40):  # OP_PLINE caps nothing, but keep lines short
        pass
    return 'PL(%d, %s)' % (len(pts), ', '.join('%s, %s' % (f2(x), f2(y)) for x, y in pts))


def curve(fn, n=14, x0=X0, x1=X1, y0=Y0, y1=Y1):
    pts = []
    for i in range(n + 1):
        t = i / n
        v = fn(t)
        pts.append((x0 + (x1 - x0) * t, y0 + (y1 - y0) * v))
    return pts


def bounce_out(t):
    n1, d1 = 7.5625, 2.75
    if t < 1 / d1: return n1 * t * t
    if t < 2 / d1:
        t -= 1.5 / d1; return n1 * t * t + 0.75
    if t < 2.5 / d1:
        t -= 2.25 / d1; return n1 * t * t + 0.9375
    t -= 2.625 / d1; return n1 * t * t + 0.984375


def elastic_out(t):
    if t in (0, 1): return t
    return 2 ** (-10 * t) * math.sin((t * 10 - 0.75) * (2 * math.pi / 3)) + 1


s = 1.70158
FUN = {
    'BEZIER': lambda t: 3 * t * t - 2 * t * t * t,
    'LINEAR': lambda t: t,
    'SINE': lambda t: 1 - math.cos(t * math.pi / 2),
    'QUAD': lambda t: t ** 2,
    'CUBIC': lambda t: t ** 3,
    'QUART': lambda t: t ** 4,
    'QUINT': lambda t: t ** 5,
    'EXPO': lambda t: 0 if t == 0 else 2 ** (10 * (t - 1)),
    'CIRC': lambda t: 1 - math.sqrt(max(0, 1 - t * t)),
    'BACK': lambda t: t * t * ((s + 1) * t - s),
    'BOUNCE': bounce_out,
    'ELASTIC': elastic_out,
}
KEYS = 'PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f)'
AXES = 'W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), '
out = []
for name in ['BEZIER', 'LINEAR', 'SINE', 'QUAD', 'CUBIC', 'QUART', 'QUINT', 'EXPO', 'CIRC', 'BACK', 'BOUNCE', 'ELASTIC']:
    fn = FUN[name]
    n = 60 if name == 'ELASTIC' else 40 if name == 'BOUNCE' else 28 if name == 'BACK' else 14
    extra = ''
    # a mark of the family in the empty corner, so the ease-in curves that look alike stay apart: the power as ticks,
    # a wave for the sine, a circle for the circular, a steep chevron for the exponential
    power = {'QUAD': 2, 'CUBIC': 3, 'QUART': 4, 'QUINT': 5}.get(name, 0)
    if power:
        extra = 'W(1.1f), ' + ''.join('L(2.4f, %s, 5.0f, %s), ' % (f2(1.8 + 1.7 * k), f2(1.8 + 1.7 * k)) for k in range(power))
    elif name == 'SINE':
        extra = 'W(1.1f), AR(3.8f, 4.0f, 1.5f, 180, 360), AR(6.8f, 4.0f, 1.5f, 0, 180), '
    elif name == 'CIRC':
        extra = 'W(1.1f), C(5.0f, 4.6f, 2.4f), '
    elif name == 'EXPO':
        extra = 'W(1.2f), PL(3, 2.6f, 7.0f, 4.4f, 1.8f, 6.2f, 7.0f), '
    if name == 'BEZIER':  # the handles, flat at both keys
        extra = 'W(1.2f), L(2.0f, 13.0f, 7.0f, 13.0f), L(9.0f, 3.0f, 14.0f, 3.0f), D(7.0f, 13.0f, 1.1f), D(9.0f, 3.0f, 1.1f), '
    top = 6.5 if name == 'ELASTIC' else Y1  # the elastic overshoots far above the end value: its end key lower
    keys = KEYS if top == Y1 else KEYS.replace('14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f',
                                               '14.0f, 4.7f, 15.8f, 6.5f, 14.0f, 8.3f, 12.2f, 6.5f')
    out.append('static const float I_AN_IP_%s[] = { %s%sHI, W(1.8f), %s, %s, END };'
               % (name, AXES, extra, pl(curve(fn, n, y1=top)), keys))
# constant: hold then jump at the next key
out.append('static const float I_AN_IP_CONSTANT[] = { %sHI, W(1.8f), PL(3, 2.0f, 13.0f, 14.0f, 13.0f, 14.0f, 3.0f), %s, END };' % (AXES, KEYS))
print('\n'.join(out))
