"""Builds the camera preview's sample (tlender_tests mocap-engine-fit) from a real ExMR project of the engine:
12 frames of its result (<kind>_mixamo.json with the asset's rest arrays and the frames), RGB MoCap's camera as
_tlender/tlender_view.py exports it (tlender_camera.json), the tracking boxes, and expected.json: each bone head's pixel
by the formula of RGB MoCap's Camera Preview (mocap/camera_ui.py: cam = points @ M[:3,:3].T + M[:3,3]; q = cam @ K.T;
q[:2] / q[2]).

    python make_expected.py <model project> [first frame]
"""
import json, sys
from pathlib import Path
import numpy as np

src = Path(sys.argv[1]); first = int(sys.argv[2]) if len(sys.argv) > 2 else 300; n = 12
out = Path(__file__).resolve().parent
kind = 'corrected_initial'
meta = json.loads((src / f'{kind}_mixamo.json').read_text(encoding='utf-8'))
frames = np.load(src / meta['frames_file'])[first:first + n].astype(np.float32)
with np.load(src / meta['asset_file']) as a:
    np.savez_compressed(out / 'sample-asset.npz', **{k: a[k] for k in ('parents', 'fbx_rest', 'fbx_rest_frames', 'fbx_display_frames', 'fbx_tip_local')})
np.save(out / 'sample-frames.npy', frames)
small = {k: meta[k] for k in ('version', 'kind', 'fps', 'names') if k in meta}
small.update(frames=n, frames_file='sample-frames.npy', asset_file='sample-asset.npz')
(out / f'{kind}_mixamo.json').write_text(json.dumps(small, indent=1), encoding='utf-8')
cam = json.loads((src / 'tlender_camera.json').read_text(encoding='utf-8'))
c = cam['cameras'][0]
c['matrices'] = c['matrices'][first:first + n] if len(c['matrices']) > 1 else c['matrices']
(out / 'tlender_camera.json').write_text(json.dumps(cam), encoding='utf-8')
with np.load(src / 'tracking.npz') as t:
    np.savez(out / 'tracking.npz', boxes=t['boxes'][first:first + n], observed=t['observed'][first:first + n], K=t['K'])
K = np.asarray(c['K'], float)
heads = []
for f in range(n):
    M = np.asarray(c['matrices'][f if len(c['matrices']) > 1 else 0], float)
    points = frames[f, :, :3, 3].astype(float)
    cam_p = points @ M[:3, :3].T + M[:3, 3]
    q = cam_p @ K.T
    heads.append((q[:, :2] / q[:, 2:]).round(4).tolist())
(out / 'expected.json').write_text(json.dumps({'source': str(src.name), 'first': first, 'heads': heads}), encoding='utf-8')
print('ok', n, 'quadros a partir de', first)
