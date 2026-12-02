# The Python references of the mocap's networks (tlender_tests mocap-nn compares src/mocap_nn.c and
# src/tflite_onnx.c against them). Run by tools/fetch_mocap_models.ps1 in its venv:
#   python tools/mocap_nn_ref.py <external/mocap>
# Reads <dir>/downloads (the official files, as downloaded) and <dir>/images (the official test images), writes
# <dir>/ref:
#   <image>.png                  the decoded image (lossless: the C side reads exactly these pixels)
#   body_<set>_<image>.bin       the official pipeline of the detector + RTMW: "TLMB", n, n x (box[5], kp[133][2], conf[133])
#                                (YOLOX as rtmlib/MMDeploy: letterbox at the top left with 114, BGR, scores > 0.3, people;
#                                RTMW as MMPose: bbox x1.25, TopDownAffine, RGB normalized, SimCC argmax / 2, the smaller
#                                of the two peaks)
#   body3d_<image>.bin           RTMW3D-L on the high set's boxes (the rtmpose3d decode: SimCC x, y as RTMW, z as
#                                (bin / 2 / 144 - 1) * 2.1744869 m): "TLM3", n, n x (box[5], kp[133][2], conf[133], z[133])
#   face_<image>.bin             MediaPipe's FaceLandmarker (IMAGE mode, the official .task): "TLMF", n,
#                                n x (lm[478][3] in pixels, blendshapes[52])
#   face_names.txt               the 52 blendshape names, in the model's order
#   tfl_<model>.bin              the three TFLite models of the .task run by LiteRT on fixed random inputs (batch of 2,
#                                one run each): "TLMT", batch, in_count, nout, out_count[nout], in, outs
import os
import struct
import sys
import zipfile

import cv2
import numpy as np
import onnxruntime as ort

root = sys.argv[1]
only = sys.argv[2] if len(sys.argv) > 2 else ""  # "body3d": only the images and the RTMW3D references
dl = os.path.join(root, "downloads")
imgdir = os.path.join(root, "images")
out = os.path.join(root, "ref")
os.makedirs(out, exist_ok=True)

SETS = {
    "high": ("yolox_m_8xb8-300e_humanart-c2c7a14a.zip", "rtmw-dw-x-l_simcc-cocktail14_270e-384x288_20231122.zip"),
    "live": ("yolox_tiny_8xb8-300e_humanart-6f3252f9.zip", "rtmw-dw-l-m_simcc-cocktail14_270e-256x192_20231122.zip"),
}


def onnx_from_zip(name):
    with zipfile.ZipFile(os.path.join(dl, name)) as z:
        entry = [n for n in z.namelist() if n.endswith("end2end.onnx")][0]
        return ort.InferenceSession(z.read(entry), providers=["CPUExecutionProvider"])


def yolox(sess, bgr):
    s = sess.get_inputs()[0].shape[2]
    h, w = bgr.shape[:2]
    ratio = min(s / h, s / w)
    padded = np.ones((s, s, 3), dtype=np.uint8) * 114
    resized = cv2.resize(bgr, (int(w * ratio), int(h * ratio)), interpolation=cv2.INTER_LINEAR)
    padded[: resized.shape[0], : resized.shape[1]] = resized
    x = padded.transpose(2, 0, 1)[None].astype(np.float32)
    dets, labels = sess.run(None, {sess.get_inputs()[0].name: x})
    dets, labels = dets[0], labels[0]
    keep = (dets[:, 4] > 0.3) & (labels == 0)
    d = dets[keep].copy()
    d[:, :4] /= ratio
    return d[np.argsort(-d[:, 4], kind="stable")]


def rtmw(sess, rgb, box):
    _, _, H, W = sess.get_inputs()[0].shape
    cx, cy = (box[0] + box[2]) * 0.5, (box[1] + box[3]) * 0.5
    bw, bh = (box[2] - box[0]) * 1.25, (box[3] - box[1]) * 1.25
    ar = W / H
    if bw > bh * ar:
        bh = bw / ar
    else:
        bw = bh * ar
    s = bw / W
    m = np.array([[1 / s, 0, W * 0.5 - cx / s], [0, 1 / s, H * 0.5 - cy / s]], dtype=np.float64)
    crop = cv2.warpAffine(rgb, m, (W, H), flags=cv2.INTER_LINEAR)
    mean = np.array([123.675, 116.28, 103.53])
    std = np.array([58.395, 57.12, 57.375])
    x = ((crop - mean) / std).transpose(2, 0, 1)[None].astype(np.float32)
    sx, sy = sess.run(None, {sess.get_inputs()[0].name: x})
    xi, yi = sx[0].argmax(1), sy[0].argmax(1)
    vx, vy = sx[0].max(1), sy[0].max(1)
    v = np.minimum(vx, vy)
    loc = np.stack([xi, yi], -1).astype(np.float32) / 2.0
    loc[v <= 0] = -1
    kp = loc / np.array([W, H]) * np.array([bw, bh]) + np.array([cx, cy]) - np.array([bw, bh]) / 2
    return kp.astype(np.float32), v.astype(np.float32)


images = sorted(f for f in os.listdir(imgdir) if f.lower().endswith((".jpg", ".png")))
with open(os.path.join(out, "images.txt"), "w") as f:
    f.write("\n".join(os.path.splitext(i)[0] for i in images) + "\n")
for name in images:
    bgr = cv2.imread(os.path.join(imgdir, name), cv2.IMREAD_COLOR)
    cv2.imwrite(os.path.join(out, os.path.splitext(name)[0] + ".png"), bgr)

def rtmw3d(sess, rgb, box):
    """RTMW3D-L: the 2D as RTMW and the depth of each point (rtmpose3d's SimCC3DLabel decode, z_range 2.1744869)."""
    _, _, H, W = sess.get_inputs()[0].shape
    cx, cy = (box[0] + box[2]) * 0.5, (box[1] + box[3]) * 0.5
    bw, bh = (box[2] - box[0]) * 1.25, (box[3] - box[1]) * 1.25
    ar = W / H
    if bw > bh * ar:
        bh = bw / ar
    else:
        bw = bh * ar
    s = bw / W
    m = np.array([[1 / s, 0, W * 0.5 - cx / s], [0, 1 / s, H * 0.5 - cy / s]], dtype=np.float64)
    crop = cv2.warpAffine(rgb, m, (W, H), flags=cv2.INTER_LINEAR)
    mean = np.array([123.675, 116.28, 103.53])
    std = np.array([58.395, 57.12, 57.375])
    x = ((crop - mean) / std).transpose(2, 0, 1)[None].astype(np.float32)
    sx, sy, sz = sess.run(None, {sess.get_inputs()[0].name: x})
    xi, yi, zi = sx[0].argmax(1), sy[0].argmax(1), sz[0].argmax(1)
    v = np.minimum(sx[0].max(1), sy[0].max(1))
    loc = np.stack([xi, yi], -1).astype(np.float32) / 2.0
    loc[v <= 0] = -1
    kp = loc / np.array([W, H]) * np.array([bw, bh]) + np.array([cx, cy]) - np.array([bw, bh]) / 2
    z = ((zi.astype(np.float32) / 2.0) / (W / 2.0) - 1.0) * 2.1744869
    return kp.astype(np.float32), v.astype(np.float32), z.astype(np.float32)


RTMW3D = "ccwb3d_td-cc_rtmw3d-l_coco-wholebody_384x288.onnx"
if os.path.exists(os.path.join(dl, RTMW3D)):
    if os.path.exists(os.path.join(dl, SETS["high"][0])):
        det = onnx_from_zip(SETS["high"][0])
    else:  # the zip already consumed: the installed detector of the tests
        det = ort.InferenceSession(os.path.join(root, "models", "yolox_m_humanart.onnx"), providers=["CPUExecutionProvider"])
    pose3d = ort.InferenceSession(os.path.join(dl, RTMW3D), providers=["CPUExecutionProvider"])
    for name in images:
        base = os.path.splitext(name)[0]
        bgr = cv2.imread(os.path.join(out, base + ".png"), cv2.IMREAD_COLOR)
        rgb = np.ascontiguousarray(bgr[:, :, ::-1])
        boxes = yolox(det, bgr)
        with open(os.path.join(out, f"body3d_{base}.bin"), "wb") as f:
            f.write(b"TLM3" + struct.pack("<i", len(boxes)))
            for b in boxes:
                kp, conf, z = rtmw3d(pose3d, rgb, b)
                f.write(b.astype(np.float32).tobytes() + kp.tobytes() + conf.tobytes() + z.tobytes())
        print("body3d", base, len(boxes), "pessoa(s)")
if only == "body3d":
    sys.exit(0)

for set_name, (det_zip, pose_zip) in SETS.items():
    det, pose = onnx_from_zip(det_zip), onnx_from_zip(pose_zip)
    for name in images:
        base = os.path.splitext(name)[0]
        bgr = cv2.imread(os.path.join(out, base + ".png"), cv2.IMREAD_COLOR)
        rgb = np.ascontiguousarray(bgr[:, :, ::-1])
        boxes = yolox(det, bgr)
        with open(os.path.join(out, f"body_{set_name}_{base}.bin"), "wb") as f:
            f.write(b"TLMB" + struct.pack("<i", len(boxes)))
            for b in boxes:
                kp, conf = rtmw(pose, rgb, b)
                f.write(b.astype(np.float32).tobytes() + kp.tobytes() + conf.tobytes())
        print(set_name, base, len(boxes), "pessoa(s)")

# The face: the official task
import mediapipe as mp
from mediapipe.tasks.python import BaseOptions
from mediapipe.tasks.python.vision import FaceLandmarker, FaceLandmarkerOptions, RunningMode

task = os.path.join(dl, "face_landmarker.task")
opts = FaceLandmarkerOptions(base_options=BaseOptions(model_asset_path=task), running_mode=RunningMode.IMAGE,
                             num_faces=4, output_face_blendshapes=True)
with FaceLandmarker.create_from_options(opts) as fl:
    for name in images:
        base = os.path.splitext(name)[0]
        bgr = cv2.imread(os.path.join(out, base + ".png"), cv2.IMREAD_COLOR)
        h, w = bgr.shape[:2]
        im = mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(bgr[:, :, ::-1]))
        r = fl.detect(im)
        with open(os.path.join(out, f"face_{base}.bin"), "wb") as f:
            f.write(b"TLMF" + struct.pack("<i", len(r.face_landmarks)))
            for k, lms in enumerate(r.face_landmarks):
                lm = np.array([[p.x * w, p.y * h, p.z * w] for p in lms], dtype=np.float32)
                bs = np.array([c.score for c in r.face_blendshapes[k]], dtype=np.float32)
                f.write(lm.tobytes() + bs.tobytes())
        if r.face_blendshapes:
            with open(os.path.join(out, "face_names.txt"), "w") as f:
                f.write("\n".join(c.category_name for c in r.face_blendshapes[0]) + "\n")
        print("rosto", base, len(r.face_landmarks))

# The TFLite models themselves (the converter's check)
from ai_edge_litert.interpreter import Interpreter

rng = np.random.default_rng(19112026)
with zipfile.ZipFile(task) as z:
    for model in ("face_detector", "face_landmarks_detector", "face_blendshapes"):
        it = Interpreter(model_content=z.read(model + ".tflite"))
        it.allocate_tensors()
        ind = it.get_input_details()[0]
        outs = it.get_output_details()
        shape = list(ind["shape"])
        x = rng.random([2] + shape[1:]).astype(np.float32)
        if model == "face_detector":
            x = x * 2 - 1
        if model == "face_blendshapes":
            x = x * 256
        res = [[], []]
        for b in range(2):
            it.set_tensor(ind["index"], x[b : b + 1])
            it.invoke()
            res[b] = [np.array(it.get_tensor(o["index"]), dtype=np.float32).reshape(-1) for o in outs]
        with open(os.path.join(out, f"tfl_{model}.bin"), "wb") as f:
            f.write(b"TLMT" + struct.pack("<iii", 2, x[0].size, len(outs)))
            f.write(struct.pack("<%di" % len(outs), *[r.size for r in res[0]]))
            f.write(x.tobytes())
            for k in range(len(outs)):
                f.write(np.concatenate([res[0][k], res[1][k]]).tobytes())
        print("tflite", model, [o["shape"].tolist() for o in outs])
