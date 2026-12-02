"""The RGB MoCap's retarget of one take onto a Mixamo character, as a reference for the Tlender's retarget (RG7).

Run with the RGB MoCap's own Python, isolated, from outside its folder (nothing of its folder is written):
    <RGB MoCap folder>\\runtime\\python.exe -I tlender/tools/rgbmocap_retarget_ref.py <take folder> <out.bin> [first] [count]
<take folder>: a character animation's take of an RGB MoCap project (projects/<p>/characters/<c>/animation-<a>/take-0):
the files its retarget worker left there (motion-source.npz, motion-neutral-calibration.npz, mixamo-canonical.npz,
motion-source-contacts.npz, motion-mixamo-before.npz, motion-mixamo-stance.npz).

What is written (little-endian, float32 unless said), in Blender's axes (Z up, the character facing -Y, +X its left):
  'TLRG', int32 version (1), int32 frames F, int32 joints J (22), float32 fps, float32 ratio (the legs' ratio theirs used)
  int32 parents[J]
  src_rest[J][3]   the source at rest as its FBX has it (the limbs in the registered neutral of fbx_bind.py), the hips
                   over the origin
  dst_rest[J][3]   the Mixamo character at rest (its 22 body joints)
  per frame f:
    src_points[J][3]  the source's joints (floor at z 0, the take's origin at x y 0)
    src_delta[J][4]   each source bone's turn from its FBX rest (w x y z): world @ neutral^T
    contact[2]        the feet's contacts the RGB MoCap used (0 / 1)
    rgb_points[J][3]  the RGB MoCap's retarget (stance: the final result), the same origin and floor
    rgb_delta[J][4]   its bones' turn from the character's rest (w x y z)
    before_points[J][3]  its rotation-only stage (motion-mixamo-before: before any contact solve)
"""
import struct
import sys
from pathlib import Path

import numpy as np
from scipy.spatial.transform import Rotation as R

A = np.array([[1.0, 0, 0], [0, 0, -1.0], [0, 1.0, 0]])  # theirs (Y up, facing +Z) to Blender's


def to_b(p):
    return p @ A.T


def rot_b(m):
    return A @ m @ A.T


def quats(m):
    q = R.from_matrix(m.reshape(-1, 3, 3)).as_quat()  # x y z w
    q = np.concatenate([q[:, 3:], q[:, :3]], 1)
    return q.reshape(m.shape[:-2] + (4,))


def main(args):
    take = Path(args[0])
    out = Path(args[1])
    first = int(args[2]) if len(args) > 2 else 0
    count = int(args[3]) if len(args) > 3 else 0
    src = dict(np.load(take / 'motion-source.npz'))
    neutral = np.load(take / 'motion-neutral-calibration.npz')['neutral']
    canon = dict(np.load(take / 'mixamo-canonical.npz'))
    active = np.load(take / 'motion-source-contacts.npz')['active']
    before = dict(np.load(take / 'motion-mixamo-before.npz'))
    stance = dict(np.load(take / 'motion-mixamo-stance.npz'))
    parents = np.asarray(src['parents'], int)
    n = len(src['points'])
    last = n if count <= 0 else min(n, first + count)
    sl = slice(first, last)
    F, J = last - first, 22
    # the source's FBX rest: each segment turned by its parent's registered neutral (fbx_bind.prepare)
    rest = np.asarray(src['rest'], float)
    fbx = rest.copy()
    for j, p in enumerate(parents):
        if p >= 0:
            fbx[j] = fbx[p] + neutral[p] @ (rest[j] - rest[p])
    fbx[:, [0, 2]] -= fbx[0, [0, 2]]  # the hips over the origin (theirs maps the root from the take's origin)
    delta = src['world'][sl] @ neutral.swapaxes(-1, -2)[None]
    origin = np.asarray(src['origin'], float)
    rgb_points = stance['points'][sl] - origin
    with open(out, 'wb') as f:
        f.write(b'TLRG')
        f.write(struct.pack('<iiiff', 1, F, J, float(src.get('fps', 30.0)), float(stance['ratio'] if 'ratio' in stance else before['ratio'])))
        f.write(np.asarray(parents, '<i4').tobytes())
        f.write(to_b(fbx).astype('<f4').tobytes())
        f.write(to_b(np.asarray(canon['rest'], float)).astype('<f4').tobytes())
        sp = to_b(src['points'][sl])
        sq = quats(rot_b(delta))
        rp = to_b(rgb_points)
        rq = quats(rot_b(stance['world'][sl]))
        bp = to_b(before['points'][sl])
        ct = active[sl, :2].astype(float)
        for i in range(F):
            for arr in (sp[i], sq[i], ct[i], rp[i], rq[i], bp[i]):
                f.write(np.asarray(arr, '<f4').tobytes())
    # what is in it
    hips = src['points'][sl, 0]
    speed = np.linalg.norm(np.diff(hips[:, [0, 2]], axis=0), axis=1) * float(src.get('fps', 30.0))
    print(f'{out.name}: frames {first}..{last - 1} of {n}, fps {float(src.get("fps", 30.0)):.2f}, ratio {float(before["ratio"]):.4f}')
    print(f'  hips: travel {np.linalg.norm(hips[-1, [0, 2]] - hips[0, [0, 2]]):.2f} m, mean speed {speed.mean():.2f} m/s; contacts L {int(ct[:, 0].sum())} R {int(ct[:, 1].sum())}')
    print(f'  source rest floor (lowest toe) {to_b(fbx)[[10, 11], 2].min():.4f} m, hips {to_b(fbx)[0, 2]:.4f} m; character hips {to_b(canon["rest"])[0, 2]:.4f} m')


if __name__ == '__main__':
    main(sys.argv[1:])
