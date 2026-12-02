# Runs the official SAM 2 video predictor (github.com/facebookresearch/sam2, Apache 2.0) on a folder of frames made by
# `tlender_tests roto-sam-ref <folder>` and writes its masks, for tests/test_roto.c to compare the Tlender's SAM 2
# path (src/roto_sam.c) with. One run per object of prompts.txt (a box at frame 0), on the CPU:
#   python tools/sam2_ref.py --repo <sam2 checkout> --ckpt sam2.1_hiera_tiny.pt --cfg configs/sam2.1/sam2.1_hiera_t.yaml
#                            --frames <folder> --out <folder>
# Writes ref_<object>.bin: "TLSAMRF2", int32 frames, width, height, then each frame's mask (the video predictor's mask at
# the video's size, rows from the top) as runs: int32 count, then count uint32 run lengths alternating 0 and 1 from 0.
import argparse
import os
import struct
import sys

import numpy as np
import torch


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--ckpt", required=True)
    ap.add_argument("--cfg", required=True)
    ap.add_argument("--frames", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    sys.path.insert(0, os.path.abspath(a.repo))
    from sam2.build_sam import build_sam2_video_predictor

    pred = build_sam2_video_predictor(a.cfg, a.ckpt, device="cpu")
    with open(os.path.join(a.frames, "prompts.txt"), encoding="utf-8") as f:
        prompts = [l.split() for l in f if l.strip()]
    os.makedirs(a.out, exist_ok=True)
    for p in prompts:
        name, box = p[0], np.array([float(v) for v in p[1:5]], dtype=np.float32)
        with torch.inference_mode():
            st = pred.init_state(video_path=a.frames)
            pred.add_new_points_or_box(st, frame_idx=0, obj_id=1, box=box)
            masks = {}
            for fi, ids, logits in pred.propagate_in_video(st):
                masks[fi] = (logits[0, 0] > 0).cpu().numpy().astype(np.uint8)
        n = len(masks)
        h, w = masks[0].shape
        with open(os.path.join(a.out, "ref_%s.bin" % name), "wb") as f:
            f.write(b"TLSAMRF2")
            f.write(struct.pack("<3i", n, w, h))
            for i in range(n):
                flat = masks[i].reshape(-1)
                change = np.flatnonzero(np.diff(flat)) + 1
                edges = np.concatenate([[0], change, [flat.size]])
                runs = np.diff(edges).astype(np.uint32)
                if flat[0]:  # runs start with zeros
                    runs = np.concatenate([[0], runs]).astype(np.uint32)
                f.write(struct.pack("<i", runs.size))
                f.write(runs.tobytes())
        print(name, n, "quadros", w, "x", h, "pixels por quadro:", [int(masks[i].sum()) for i in range(n)])


if __name__ == "__main__":
    main()
