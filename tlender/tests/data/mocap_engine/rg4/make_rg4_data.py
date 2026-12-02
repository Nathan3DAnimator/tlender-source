"""Makes the small RG4 test data (tlender_tests mocap-rg4) with RGB MoCap's own code.

    <RGB MoCap>/runtime/python.exe -I make_rg4_data.py <RGB MoCap code folder> <this folder>

contacts.npz      a correction's contacts (segments (S, 6), automatic (A, 3)) for a 12-frame motion
face_capture.npz  a face capture of 12 frames (one person, some frames without a face) as face_capture.py writes it, plus
                  `expected_smooth` = face_smoothing.smooth_face_values of it (RGB MoCap's One Euro) to compare against
"""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, sys.argv[1])
out = Path(sys.argv[2])
from mocap.face_data import CHANNELS  # noqa: E402
from mocap.face_smoothing import smooth_face_values  # noqa: E402

np.savez_compressed(out / 'contacts.npz',
                    segments=np.asarray([[0, 0, 5, .1, 0, .2], [0, 7, 12, .1, 0, .3], [1, 2, 9, -.1, 0, .25]], dtype=np.float64),
                    automatic=np.asarray([[0, 0, 5], [0, 7, 12], [1, 2, 8]], dtype=np.int64),
                    planner_version=np.int32(1))

rng = np.random.default_rng(7)
frames = 12
valid = np.ones((1, frames), bool)
valid[0, [0, 5, 6]] = False
values = np.clip(rng.random((1, frames, 52)).astype(np.float32) * 0.6 + np.linspace(0, .3, frames, dtype=np.float32)[None, :, None], 0, 1)
values[~valid] = 0
identity = '[2, [1000, 1700000000000000000], 12, 30, 0.0, [[1, "tracking.npz", [10, 1700000000000000001]]]]'
smooth = smooth_face_values(values[0], valid[0], 30.0, CHANNELS)
np.savez_compressed(out / 'face_capture.npz', identity=identity, ids=np.asarray([1], np.int32), channels=np.asarray(CHANNELS),
                    valid=valid, values=values, offsets=np.zeros((1, frames, 4, 2), np.float32),
                    indices=np.zeros((4, 3), np.int32), weights=np.zeros((4, 3), np.float32), binding_type='test',
                    expected_smooth=smooth.astype(np.float32))
print('ok')
