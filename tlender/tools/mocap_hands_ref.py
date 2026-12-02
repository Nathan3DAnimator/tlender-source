# The Python references of the mocap's hand network (MC8: tlender_tests mocap-hands compares src/mocap_hands_nn.c and
# the TFLite -> ONNX converter against them). Run by tools/fetch_mocap_models.ps1 in its venv:
#   python tools/mocap_hands_ref.py <external/mocap>
# Reads <dir>/downloads/hand_landmarker.task (the official file) and <dir>/images_hands (MediaPipe's official test
# images of hands), writes <dir>/ref:
#   <image>.png                  the decoded image (lossless: the C side reads exactly these pixels)
#   hand_images.txt              the images, one per line
#   hand_<image>.bin             MediaPipe's HandLandmarker (IMAGE mode, the official .task, up to 2 hands): "TLMH", n,
#                                n x (right[1], lm[21][3] in pixels (z in pixels of the width), world[21][3] meters)
#                                ("right": the score of the category "Right" as the task names it: a mirrored image)
#   tfl_hand_<model>.bin         the two TFLite models of the .task run by LiteRT on fixed random inputs (batch of 2,
#                                one run each), the same layout as mocap_nn_ref.py's: "TLMT", batch, in_count, nout,
#                                out_count[nout], in, outs
import os
import struct
import sys
import zipfile

import cv2
import numpy as np

root = sys.argv[1]
dl = os.path.join(root, "downloads")
imgdir = os.path.join(root, "images_hands")
out = os.path.join(root, "ref")
os.makedirs(out, exist_ok=True)
task = os.path.join(dl, "hand_landmarker.task")

IMAGES = ["thumb_up", "pointing_up", "pointing_up_rotated", "victory", "fist"]
for base in IMAGES:
    bgr = cv2.imread(os.path.join(imgdir, base + ".jpg"), cv2.IMREAD_COLOR)
    cv2.imwrite(os.path.join(out, base + ".png"), bgr)
with open(os.path.join(out, "hand_images.txt"), "w") as f:
    f.write("\n".join(IMAGES) + "\n")

import mediapipe as mp
from mediapipe.tasks.python import BaseOptions
from mediapipe.tasks.python.vision import HandLandmarker, HandLandmarkerOptions, RunningMode

opts = HandLandmarkerOptions(base_options=BaseOptions(model_asset_path=task), running_mode=RunningMode.IMAGE, num_hands=2)
with HandLandmarker.create_from_options(opts) as hl:
    for base in IMAGES:
        bgr = cv2.imread(os.path.join(out, base + ".png"), cv2.IMREAD_COLOR)
        h, w = bgr.shape[:2]
        im = mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(bgr[:, :, ::-1]))
        r = hl.detect(im)
        with open(os.path.join(out, f"hand_{base}.bin"), "wb") as f:
            f.write(b"TLMH" + struct.pack("<i", len(r.hand_landmarks)))
            for k, lms in enumerate(r.hand_landmarks):
                c = r.handedness[k][0]
                right = c.score if c.category_name == "Right" else 1.0 - c.score
                lm = np.array([[p.x * w, p.y * h, p.z * w] for p in lms], dtype=np.float32)
                wl = np.array([[p.x, p.y, p.z] for p in r.hand_world_landmarks[k]], dtype=np.float32)
                f.write(struct.pack("<f", right) + lm.tobytes() + wl.tobytes())
        print("mão", base, len(r.hand_landmarks), [hd[0].category_name for hd in r.handedness])

# The TFLite models themselves (the converter's check)
from ai_edge_litert.interpreter import Interpreter

rng = np.random.default_rng(19112026)
with zipfile.ZipFile(task) as z:
    for model in ("hand_detector", "hand_landmarks_detector"):
        it = Interpreter(model_content=z.read(model + ".tflite"))
        it.allocate_tensors()
        ind = it.get_input_details()[0]
        outs = it.get_output_details()
        shape = list(ind["shape"])
        x = rng.random([2] + shape[1:]).astype(np.float32)
        res = [[], []]
        for b in range(2):
            it.set_tensor(ind["index"], x[b : b + 1])
            it.invoke()
            res[b] = [np.array(it.get_tensor(o["index"]), dtype=np.float32).reshape(-1) for o in outs]
        with open(os.path.join(out, f"tfl_hand_{model}.bin"), "wb") as f:
            f.write(b"TLMT" + struct.pack("<iii", 2, x[0].size, len(outs)))
            f.write(struct.pack("<%di" % len(outs), *[r.size for r in res[0]]))
            f.write(x.tobytes())
            for k in range(len(outs)):
                f.write(np.concatenate([res[0][k], res[1][k]]).tobytes())
        print("tflite", model, [o["name"] for o in outs], [o["shape"].tolist() for o in outs])
