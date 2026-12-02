# The reference of the key's matting (tlender_tests key): ViTMatte-S as the authors publish it (hustvl's weights on
# Hugging Face, through transformers' VitMatteForImageMatting and VitMatteImageProcessor, PyTorch on the CPU) on the
# image and trimap that `tlender_tests key-ref <folder>` writes; the alpha goes to <folder>/key_ref_alpha_s.u16 (16-bit
# little endian, top row first). With --onnx <model.onnx> it also runs the ONNX the app downloads (Xenova's conversion
# of the same weights) through onnxruntime and prints how far it is from PyTorch.
# Run by tools/fetch_matte_models.ps1 -Ref, in its venv (torch CPU, transformers < 5, pillow, onnxruntime).
#   python matte_ref.py <folder> [--onnx <model.onnx>]
import argparse
import os
import sys

import numpy as np
import torch
from PIL import Image
from transformers import VitMatteForImageMatting, VitMatteImageProcessor

REPO = "hustvl/vitmatte-small-composition-1k"
REVISION = "6a58ad7646403c1df626fbd746900aec7361ea1d"  # pinned (the model card's license: apache-2.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--onnx", default="")
    a = ap.parse_args()
    img = Image.open(os.path.join(a.folder, "key_ref_rgb.png")).convert("RGB")
    tri = Image.open(os.path.join(a.folder, "key_ref_tri.png")).convert("L")
    proc = VitMatteImageProcessor.from_pretrained(REPO, revision=REVISION)
    model = VitMatteForImageMatting.from_pretrained(REPO, revision=REVISION).eval()
    inputs = proc(images=img, trimaps=tri, return_tensors="pt")
    with torch.no_grad():
        alpha = model(**inputs).alphas[0, 0].numpy()
    w, h = img.size
    alpha = np.clip(alpha[:h, :w], 0, 1)
    out = (np.round(alpha * 65535.0)).astype("<u2")
    out.tofile(os.path.join(a.folder, "key_ref_alpha_s.u16"))
    print(f"PyTorch {REPO}: {w}x{h}, alpha {alpha.min():.3f}..{alpha.max():.3f}, unknown {np.mean(np.array(tri) == 128):.3f}")
    if a.onnx:
        import onnxruntime as ort
        s = ort.InferenceSession(a.onnx, providers=["CPUExecutionProvider"])
        x = inputs["pixel_values"].numpy()
        o = s.run(None, {"pixel_values": x})[0][0, 0][:h, :w]
        d = np.abs(np.clip(o, 0, 1) - alpha)
        print(f"ONNX {os.path.basename(a.onnx)}: mean |diff| {d.mean():.6f}, max {d.max():.5f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
