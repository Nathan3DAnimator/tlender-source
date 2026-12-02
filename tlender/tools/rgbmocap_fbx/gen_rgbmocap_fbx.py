"""Gera FBX de teste com o escritor do próprio RGB MoCap (mocap/fbx_writer.py) a partir de um projeto (só leitura)
e grava a verdade (juntas no mundo, eixos dos ossos) em JSON para o teste do Tlender.

uso: <runtime>/python.exe -I gen_rgbmocap_fbx.py <raiz RGB MoCap> <pasta do modelo no projeto> <kind> <prefixo> <saida>
     [primeiro quadro] [quadros]
"""
import json
import os
import sys

root, project, kind, prefix, out = sys.argv[1:6]
first = int(sys.argv[6]) if len(sys.argv) > 6 else 300
count = int(sys.argv[7]) if len(sys.argv) > 7 else 8
sys.path.insert(0, root)
import numpy as np  # noqa: E402
from mocap.fbx_writer import write, _arm_bind  # noqa: E402

info = json.load(open(os.path.join(project, kind + '_mixamo.json'), encoding='utf-8'))
with np.load(os.path.join(project, info['asset_file']), allow_pickle=False) as d:
    a = {k: d[k] for k in ('parents', 'fbx_rest', 'fbx_rest_frames', 'fbx_display_frames', 'fbx_tip_local')}
frames = np.load(os.path.join(project, info['frames_file']), mmap_mode='r', allow_pickle=False)
frames = np.array(frames[first:first + count], dtype=np.float64)
names = info['names']
fps = float(info['fps'])
os.makedirs(out, exist_ok=True)

truth = dict(names=names, parents=[int(p) for p in a['parents']], fps=fps, source=prefix, first_source_frame=first,
             frames=[], binds={})
for t in range(count):
    pos = frames[t, :, :3, 3]
    rot = frames[t, :, :3, :3] @ a['fbx_display_frames']
    truth['frames'].append(dict(pos=pos.round(9).tolist(), rot=rot.reshape(len(names), 9).round(9).tolist()))

variants = [('none', None, False), ('t', 't', False), ('a', 'a', False), ('t_ref', 't', True), ('a_ref', 'a', True),
            ('none_ref', None, True)]
for tag, rest_pose, ref in variants:
    path = os.path.join(out, f'{prefix}_{tag}.fbx')
    if os.path.exists(path):
        os.remove(path)
    write(path, names, a['parents'], a['fbx_rest'], a['fbx_rest_frames'], a['fbx_display_frames'], a['fbx_tip_local'],
          frames, fps, prepend_tpose=ref, rest_pose=rest_pose)
    if rest_pose is None:
        bp, ba = a['fbx_rest'], a['fbx_rest_frames']
    else:
        bp, ba, _ = _arm_bind(names, a['parents'], a['fbx_rest'], a['fbx_rest_frames'], rest_pose)
    # the reference frame's axes in the world: the bind axes with a rest pose; without one (the actor's rest) the
    # writer keys each bone at its display axes (fbx_writer.write: pose = display[p].T @ display[j])
    ref_rot = ba if rest_pose is not None else a['fbx_display_frames']
    truth['binds'][tag] = dict(pos=np.asarray(bp, float).round(9).tolist(),
                               rot=np.asarray(ba, float).reshape(len(names), 9).round(9).tolist(), ref=ref,
                               ref_rot=np.asarray(ref_rot, float).reshape(len(names), 9).round(9).tolist())
    print(path, os.path.getsize(path))
json.dump(truth, open(os.path.join(out, prefix + '_truth.json'), 'w'), separators=(',', ':'))
