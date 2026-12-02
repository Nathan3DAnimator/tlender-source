# Compares two strand dumps of tools/psys_hair_ref.py (e.g. a file and the same file exported by Tlender, each dumped
# by Blender): every strand both have, by system, mode and index. Plain Python (no Blender).
#   python tools/psys_hair_cmp.py <a.txt> <b.txt> [limit_m]
import math
import sys


def read(path):
    out = {}
    cur = None
    with open(path) as f:
        for line in f:
            t = line.split()
            if not t:
                continue
            if t[0] == 'psys':
                cur = (t[1], t[3])  # object, mode (the system's name may differ)
                out.setdefault(cur, {})
            elif t[0] == 's' and cur:
                i, n = int(t[1]), int(t[2])
                v = list(map(float, t[3:3 + 3 * n]))
                out[cur][i] = [v[k:k + 3] for k in range(0, len(v), 3)]
    return out


def main():
    a, b = read(sys.argv[1]), read(sys.argv[2])
    limit = float(sys.argv[3]) if len(sys.argv) > 3 else 1e-4
    worst_all, bad = 0.0, 0
    for key in sorted(a):
        if key not in b:
            print('%s %s: missing in b' % key)
            bad += 1
            continue
        worst, n, cnt = 0.0, 0, 0
        for i, pa in a[key].items():
            pb = b[key].get(i)
            if pb is None:
                continue
            n += 1
            if len(pa) != len(pb):
                cnt += 1
            for p, q in zip(pa, pb):
                worst = max(worst, math.dist(p, q))
        worst_all = max(worst_all, worst)
        if worst > limit or cnt or n == 0:
            bad += 1
            print('%s %s: %d strands, worst %.3g m, %d counts differ' % (key[0], key[1], n, worst, cnt))
    print('%d systems, worst %.3g m, %d over the limit' % (len(a), worst_all, bad))
    sys.exit(1 if bad else 0)


main()
