"""The Mocap tab's Export with Root motion "in place" (the Tlender's choice, mocap_engine_scene.h): RGB MoCap's own
export (save_fbx / copy_bvh, mocap.source_export_worker) run in this process with the travel on the floor taken out,
the same way the scene does it: a 1 s moving average of the hips over the floor (X and Z, Y up) subtracted from every
bone. The sway, the turns, the height and the jumps stay.

FBX: the frames file the export reads (`<kind>_mixamo.json` frames_file, frames x bones x 4 x 4) is swapped for a copy
already in place (numpy.load answers the copy), so RGB MoCap's writer writes it as it is. BVH: RGB MoCap copies its
committed .bvh; the copy written is then put in place (the root's X and Z position channels).
Called by tlender_run.py with RGB_MOCAP_TLENDER_INPLACE=1 on save_fbx and copy_bvh.
"""
from __future__ import annotations

import json
import os
import sys
from pathlib import Path


def travel(xz, fps):
    """The moving average of the hips over the floor: half a second each side (fewer at the ends)."""
    import numpy as np
    n = len(xz)
    half = max(1, int(round((fps if fps > 0 else 30.0) * 0.5)))
    c = np.concatenate([np.zeros((1, 2)), np.cumsum(xz, axis=0)])
    out = np.empty_like(xz)
    for f in range(n):
        a, b = max(0, f - half), min(n - 1, f + half)
        out[f] = (c[b + 1] - c[a]) / (b - a + 1)
    return out


def in_place_frames(src: Path, dst: Path, fps: float) -> None:
    import numpy as np
    fr = np.load(src).astype(np.float64)
    off = travel(fr[:, 0, [0, 2], 3], fps)
    fr[:, :, 0, 3] -= off[:, None, 0]
    fr[:, :, 2, 3] -= off[:, None, 1]
    np.save(dst, fr.astype(np.load(src, mmap_mode='r').dtype))


def in_place_bvh(path: Path, fps_default: float = 30.0) -> None:
    """The root's X and Z position channels of a BVH put in place (the first joint's channels)."""
    import numpy as np
    lines = path.read_text(encoding='utf-8').splitlines()
    chan_line = next(i for i, l in enumerate(lines) if l.strip().upper().startswith('CHANNELS'))
    names = lines[chan_line].split()[2:]
    if 'Xposition' not in names or 'Zposition' not in names:
        return
    ix, iz = names.index('Xposition'), names.index('Zposition')
    m = next(i for i, l in enumerate(lines) if l.strip().upper() == 'MOTION')
    fps = fps_default
    first = m + 1
    while first < len(lines) and not lines[first].strip()[:1].lstrip('-').replace('.', '', 1).isdigit():
        low = lines[first].strip().lower()
        if low.startswith('frame time'):
            t = float(low.split(':', 1)[1])
            fps = 1.0 / t if t > 0 else fps_default
        first += 1
    rows = [l.split() for l in lines[first:] if l.strip()]
    if not rows:
        return
    xz = np.array([[float(r[ix]), float(r[iz])] for r in rows])
    off = travel(xz, fps)
    k = 0
    for i in range(first, len(lines)):
        if not lines[i].strip():
            continue
        r = lines[i].split()
        r[ix] = f'{float(r[ix]) - off[k, 0]:.6f}'
        r[iz] = f'{float(r[iz]) - off[k, 1]:.6f}'
        lines[i] = ' '.join(r)
        k += 1
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')


def run(home: Path, stage: str, args: list[str]) -> int:
    import numpy as np
    from mocap.runtime_registry import activate
    from mocap.worker_progress import emit
    activate(home, 'shared')
    request = Path(args[args.index('--output') + 1])
    rows = json.loads(request.read_text(encoding='utf-8'))
    swaps = {}
    cache = home / 'cache' / 'tlender_inplace'
    cache.mkdir(parents=True, exist_ok=True)
    for row in rows:
        project, kind = Path(row['project']), row['kind']
        meta = project / (kind + '_mixamo.json')
        if not meta.is_file():
            continue
        info = json.loads(meta.read_text(encoding='utf-8'))
        src = (project / info['frames_file']).resolve()
        dst = cache / (f'{abs(hash(str(src))):x}_' + Path(info['frames_file']).name)
        in_place_frames(src, dst, float(info.get('fps', 30.0)))
        swaps[str(src).lower()] = dst
    original = np.load

    def load(file, *a, **k):
        try:
            key = str(Path(file).resolve()).lower()
        except TypeError:
            key = ''
        if key in swaps:
            file = swaps[key]
        return original(file, *a, **k)

    np.load = load
    targets = [Path(r['target']) for r in rows]
    sys.argv = ['mocap.worker', stage, *args]
    from mocap.source_export_worker import main as save_main
    code = save_main(emit)
    np.load = original
    if code == 0 and stage == 'copy_bvh':
        for t in targets:
            if t.is_file():
                in_place_bvh(t)
    for dst in swaps.values():
        try:
            os.remove(dst)
        except OSError:
            pass
    return code
