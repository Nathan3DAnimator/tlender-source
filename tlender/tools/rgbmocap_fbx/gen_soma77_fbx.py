"""FBX SOMA Native77 sintético com o escritor do RGB MoCap (o mesmo caminho do gemx_skeleton_export.write).
O GEM-X não está instalado: o esqueleto (nomes/pais) é o da tabela SKL_SOMA77 do Tlender e o repouso é um boneco
genérico; os quadros giram juntas por FK (deslocamentos rígidos, como o escritor exige)."""
import json
import os
import sys

root, out = sys.argv[1:3]
sys.path.insert(0, root)
import numpy as np  # noqa: E402
from scipy.spatial.transform import Rotation  # noqa: E402
from mocap.fbx_writer import write  # noqa: E402
from mocap.bone_overlay import reference_frame  # noqa: E402

J = []


def add(name, parent, pos):
    J.append((name, parent, np.array(pos, float)))


add('Hips', None, (0, 1.0, 0))
add('Spine1', 'Hips', (0, 1.1, 0)); add('Spine2', 'Spine1', (0, 1.2, 0)); add('Chest', 'Spine2', (0, 1.3, 0))
add('Neck1', 'Chest', (0, 1.42, 0)); add('Neck2', 'Neck1', (0, 1.47, 0)); add('Head', 'Neck2', (0, 1.52, 0))
add('HeadEnd', 'Head', (0, 1.72, 0)); add('Jaw', 'Head', (0, 1.5, 0.05))
add('LeftEye', 'Head', (0.03, 1.6, 0.08)); add('RightEye', 'Head', (-0.03, 1.6, 0.08))
for side, s in (('Left', 1), ('Right', -1)):
    add(side + 'Shoulder', 'Chest', (s * 0.02, 1.38, 0)); add(side + 'Arm', side + 'Shoulder', (s * 0.16, 1.38, 0))
    add(side + 'ForeArm', side + 'Arm', (s * 0.44, 1.38, 0)); add(side + 'Hand', side + 'ForeArm', (s * 0.70, 1.38, 0))
    h = side + 'Hand'
    add(h + 'Thumb1', h, (s * 0.72, 1.37, 0.03)); add(h + 'Thumb2', h + 'Thumb1', (s * 0.75, 1.37, 0.045))
    add(h + 'Thumb3', h + 'Thumb2', (s * 0.78, 1.37, 0.055)); add(h + 'ThumbEnd', h + 'Thumb3', (s * 0.80, 1.37, 0.06))
    for k, f in enumerate(('Index', 'Middle', 'Ring', 'Pinky')):
        z = 0.03 - 0.02 * k
        add(h + f + '1', h, (s * 0.71, 1.38, z * 0.5)); add(h + f + '2', h + f + '1', (s * 0.79, 1.38, z))
        add(h + f + '3', h + f + '2', (s * 0.83, 1.38, z)); add(h + f + '4', h + f + '3', (s * 0.86, 1.38, z))
        add(h + f + 'End', h + f + '4', (s * 0.88, 1.38, z))
for side, s in (('Left', 1), ('Right', -1)):
    add(side + 'Leg', 'Hips', (s * 0.1, 0.95, 0)); add(side + 'Shin', side + 'Leg', (s * 0.1, 0.52, 0.01))
    add(side + 'Foot', side + 'Shin', (s * 0.1, 0.09, 0)); add(side + 'ToeBase', side + 'Foot', (s * 0.1, 0.02, 0.13))
    add(side + 'ToeEnd', side + 'ToeBase', (s * 0.1, 0.02, 0.2))
assert len(J) == 77, len(J)
names = [j[0] for j in J]
index = {n: i for i, n in enumerate(names)}
parents = np.array([-1 if j[1] is None else index[j[1]] for j in J])
rest = np.array([j[2] for j in J])
ends = np.zeros((77, 3))
directions = np.zeros((77, 3))
for j in range(77):
    kids = np.flatnonzero(parents == j)
    if len(kids):
        pref = {'Hips': 'Spine1', 'Head': 'HeadEnd'}.get(names[j])
        tail = rest[index[pref]] if pref else rest[kids].mean(0)
        directions[j] = tail - rest[j]
    else:
        directions[j] = (rest[j] - rest[parents[j]]) * 0.3
directions[np.linalg.norm(directions, axis=1) < .001] = (0., .02, 0.)
display = np.stack([reference_frame(d) for d in directions])
tips = np.einsum('nji,nj->ni', display, directions)

count, fps = 6, 30.0
rng = np.random.default_rng(7)
frames = np.zeros((count, 77, 4, 4))
for t in range(count):
    local = Rotation.from_rotvec(rng.normal(0, 0.15, (77, 3)) * (t + 1) / count).as_matrix()
    W = np.zeros((77, 3, 3)); P = np.zeros((77, 3))
    for j in range(77):
        p = parents[j]
        if p < 0:
            W[j] = local[j]; P[j] = rest[j] + [0.05 * t, 0.01 * t, -0.02 * t]
        else:
            W[j] = W[p] @ local[j]; P[j] = P[p] + W[p] @ (rest[j] - rest[p])
    frames[t] = np.eye(4); frames[t, :, :3, :3] = W; frames[t, :, :3, 3] = P

os.makedirs(out, exist_ok=True)
path = os.path.join(out, 'soma77_t.fbx')
if os.path.exists(path):
    os.remove(path)
write(path, names, parents, rest, display, display, tips, frames, fps, expected_bones=77, rest_pose='t')
truth = dict(names=names, parents=parents.tolist(), fps=fps, source='soma77', frames=[])
for t in range(count):
    truth['frames'].append(dict(pos=frames[t, :, :3, 3].round(9).tolist(),
                                rot=(frames[t, :, :3, :3] @ display).reshape(77, 9).round(9).tolist()))
json.dump(truth, open(os.path.join(out, 'soma77_truth.json'), 'w'), separators=(',', ':'))
print(path, os.path.getsize(path))
