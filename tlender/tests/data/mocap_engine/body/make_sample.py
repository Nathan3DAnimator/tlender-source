"""Builds the boneco's sample (tlender_tests mocap-engine-body) without any body model data: the 10 frames of the rig
sample (../rig: the Humanoid52 result of a real ExMR project) and a synthetic "body" laid out like RGB MoCap's SMPL-X
files (two rings of 6 vertices around each of the 52 bones, a few pose-corrective directions), in the same files the
`rig` stage writes:
  sample_mixamo.json            the rig's json + display_binding_file / display_mesh_file
  sample_mesh.json              asset (the LBS asset, relative here) + frames_file (the source surface's frames)
  sample-lbs.npz                packed (template, 20 shapes, 486 pose directions, 55 weights per vertex), faces
  sample-display-binding.npz    vertices, frames (55 x 3 x 3), rest, parents, betas
  sample-display-mesh.npy       frames x 1389 (55 transforms, 486 features, 23 zeros)
  sample-source.npy             frames x 1389 (the source surface's frames)
  expected.npz                  RGB MoCap's surfaces (mocap/rig_mesh.py and mocap/mesh_data.py reference_vertices,
                                copied below) at frames 0 and 9, to check Tlender's reimplementation
The canonical rest is not the FBX bind: each bone frame is turned about its head (the fit has to undo that).
Run with any Python that has NumPy: python make_sample.py
"""
import json
from pathlib import Path
import shutil
import numpy as np

HERE = Path(__file__).resolve().parent
RIG = HERE.parent / 'rig'
JS = tuple(range(22)) + (37, 38, 39, 25, 26, 27, 28, 29, 30, 34, 35, 36, 31, 32, 33,
                         52, 53, 54, 40, 41, 42, 43, 44, 45, 49, 50, 51, 46, 47, 48)


def rx(a):
    c, s = np.cos(a), np.sin(a)
    return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])


def rig_reference(packed, frame, binding, count):  # mocap/rig_mesh.py reference_vertices
    packed = np.asarray(packed); n = count * 3
    pose = packed[n * 21:n * 507].reshape(486, n)
    weights = packed[n * 507:].reshape(count, 55)
    delta = (np.asarray(frame)[880:1366] @ pose).reshape(count, 3)
    transport = (weights @ binding['frames'].reshape(55, 9)).reshape(count, 3, 3)
    vertices = binding['vertices'] + np.einsum('vij,vj->vi', transport, delta)
    transforms = (weights @ np.asarray(frame)[:880].reshape(55, 16)).reshape(count, 4, 4)
    return np.einsum('vij,vj->vi', transforms[:, :3, :3], vertices) + transforms[:, :3, 3]


def source_reference(packed, frame, count):  # mocap/mesh_data.py reference_vertices
    cursor = count * 3
    template = packed[:cursor].reshape(count, 3)
    shapes = packed[cursor:cursor + count * 3 * 20].reshape(20, count * 3)
    cursor += count * 3 * 20
    poses = packed[cursor:cursor + count * 3 * 486].reshape(486, count * 3)
    cursor += count * 3 * 486
    weights = packed[cursor:].reshape(count, 55)
    posed = template + (frame[1366:1386] @ shapes + frame[880:1366] @ poses).reshape(count, 3)
    transforms = (weights @ frame[:880].reshape(55, 16)).reshape(count, 4, 4)
    return np.einsum("vij,vj->vi", transforms[:, :3, :3], posed) + transforms[:, :3, 3] + frame[-3:]


def main():
    info = json.loads((RIG / 'sample_mixamo.json').read_text(encoding='utf-8'))
    asset = np.load(RIG / info['asset_file'])
    frames = np.load(RIG / info['frames_file']).astype(float)  # F x 52 x 4 x 4
    rest, rf, disp, parents = asset['fbx_rest'], asset['fbx_rest_frames'], asset['fbx_display_frames'], asset['parents']
    F = len(frames)
    # canonical bone frames: the bind turned about each head
    Q = np.stack([rf[j] @ rx(np.deg2rad(18.0 * np.sin(1.7 * j + .3))) for j in range(52)])
    can = np.tile(np.eye(4), (52, 1, 1)); can[:, :3, :3] = Q; can[:, :3, 3] = rest
    children = [[c for c in range(52) if parents[c] == j] for j in range(52)]
    verts, cols, faces = [], [], []
    for j in range(52):
        end = rest[children[j]].mean(0) - rest[j] if children[j] else disp[j] @ np.array([0, .05, 0])
        length = max(np.linalg.norm(end), .02)
        for ring, t in enumerate((.25, .75)):
            for k in range(6):
                a = 2 * np.pi * k / 6
                local = np.array([.02 * np.cos(a), t * length, .02 * np.sin(a)])  # the display frame: Y along the bone
                verts.append(Q[j] @ local + rest[j])  # Q: the canonical bone frame (Y along the bone)
                w = np.zeros(55)
                if ring == 0 and parents[j] >= 0: w[JS[j]] = .7; w[JS[parents[j]]] = .3
                elif j == 15: w[15] = .8; w[22] = .2  # the jaw rides on the head
                else: w[JS[j]] = 1
                cols.append(w)
        b = 12 * j
        for k in range(6):
            k1 = (k + 1) % 6
            faces += [(b + k, b + k1, b + 6 + k1), (b + k, b + 6 + k1, b + 6 + k)]
    V = np.array(verts); W = np.array(cols); n = len(V); n3 = n * 3
    rng = np.random.default_rng(7)
    posedirs = np.zeros((486, n3))
    for k in (0, 9 * 3 + 4, 9 * 17 + 2):  # three features (left hip, left knee, right elbow), a few mm each
        posedirs[k] = rng.normal(0, .004, n3)
    template = V.copy()
    packed = np.concatenate((template.reshape(-1), np.zeros(20 * n3), posedirs.reshape(-1), W.reshape(-1))).astype(np.float32)
    bind_frames = np.stack([rx(np.deg2rad(10.0 * np.cos(j))) for j in range(55)])
    binding = dict(vertices=V.astype(np.float32), frames=bind_frames.astype(np.float32), local=bind_frames.astype(np.float32),
                   rest=np.zeros((55, 3), np.float32), parents=np.arange(-1, 54), betas=np.zeros(10, np.float32))
    display = np.zeros((F, 1389), np.float32)
    for f in range(F):
        T = np.tile(np.eye(4), (55, 1, 1))
        for j in range(52):
            P = np.eye(4); P[:3, :3] = frames[f, j, :3, :3] @ disp[j]; P[:3, 3] = frames[f, j, :3, 3]
            T[JS[j]] = P @ np.linalg.inv(can[j])
        T[22] = T[23] = T[24] = T[15]
        display[f, :880] = T.reshape(-1)
        for k in (0, 9 * 3 + 4, 9 * 17 + 2):
            display[f, 880 + k] = .3 * np.sin(f * .7 + k)
    for name in ('sample-asset.npz', 'sample-frames.npy'):
        shutil.copyfile(RIG / name, HERE / name)
    info['display_binding_file'] = 'sample-display-binding.npz'
    info['display_mesh_file'] = 'sample-display-mesh.npy'
    (HERE / 'sample_mixamo.json').write_text(json.dumps(info, indent=0), encoding='utf-8')
    (HERE / 'sample_mesh.json').write_text(json.dumps(dict(version=1, asset='sample-lbs.npz', frames_file='sample-source.npy',
                                                           frames=F), indent=0), encoding='utf-8')
    np.savez_compressed(HERE / 'sample-lbs.npz', packed=packed, faces=np.array(faces, np.uint32), vertex_count=np.array(n))
    np.savez(HERE / 'sample-display-binding.npz', **binding)
    np.save(HERE / 'sample-display-mesh.npy', display)
    np.save(HERE / 'sample-source.npy', display)
    b = {k: binding[k].astype(float) if k in ('vertices', 'frames') else binding[k] for k in binding}
    np.savez(HERE / 'expected.npz', rig0=rig_reference(packed, display[0], b, n).astype(np.float32),
             rig9=rig_reference(packed, display[F - 1], b, n).astype(np.float32),
             source0=source_reference(packed.astype(float), display[0].astype(float), n).astype(np.float32))
    print(n, 'vertices,', len(faces), 'faces,', F, 'frames')


if __name__ == '__main__':
    main()
