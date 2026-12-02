# Exports SAM 2.1 (Meta, Apache 2.0: github.com/facebookresearch/sam2) to the ONNX models the Tlender's rotoscoping
# uses (src/roto_sam.c). The official repository has no ONNX export: this script wraps the official modules, built by
# the official build_sam2_video_predictor with the official checkpoint, and exports them. Only the memory attention is
# rewritten here (same weights and math): its rotary encoding uses complex numbers and a slice by an integer argument,
# which do not export; here it is cos/sin and the spatial memory and the object pointers come in separate inputs.
#
#   python tools/sam2_export.py --repo <sam2 checkout> --ckpt sam2.1_hiera_tiny.pt --cfg configs/sam2.1/sam2.1_hiera_t.yaml
#                               --out <folder> [--check]
#
# Models (batch 1, 1024 x 1024 frames, normalized with the ImageNet mean/std like SAM2Transforms):
#   sam2_encoder.onnx     image [1,3,1024,1024] -> feat [1,256,64,64], pos [1,256,64,64], hr0 [1,32,256,256],
#                         hr1 [1,64,128,128]   (hr0/hr1 already through the decoder's conv_s0/conv_s1)
#   sam2_decoder_multi.onnx / sam2_decoder_single.onnx
#                         pix [1,256,64,64], hr0, hr1, coords [1,N,2] (1024 space), labels [1,N] (1 in, 0 out,
#                         2/3 box corners, -1 pad), mask_in [1,1,256,256], has_mask [1]
#                         -> masks [1,M,256,256] (logits), ious [1,M], ptrs [1,M,256] (object pointers, with the
#                         no-object mix), score [1,1] (object score logit); M = 3 or 1
#   sam2_mem_encoder.onnx pix [1,256,64,64] (raw frame feature), mask [1,1,256,256] (logits), score [1,1],
#                         from_pts [1] -> mem [1,64,64,64], mem_pos [1,64,64,64]
#   sam2_mem_attention.onnx
#                         feat [1,256,64,64], pos [1,256,64,64], mem [Nm,64,64,64], mem_pos [Nm,64,64,64],
#                         mem_tidx [Nm] (index into the temporal encodings: num_maskmem - t_pos - 1), ptr [P,256],
#                         ptr_t [P] (signed frame distance / t_diff_max) -> pix [1,256,64,64]
#   sam2_mask_down.onnx   mask [1,1,1024,1024] -> [1,1,256,256] (the mask-as-output path's downsample)
# Plus sam2_consts.bin: no_mem_embed [256] (added to the feature of a conditioning frame).
import argparse
import os
import sys
import struct

import torch
import torch.nn as nn
import torch.nn.functional as F


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--ckpt", required=True)
    ap.add_argument("--cfg", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--opset", type=int, default=17)
    ap.add_argument("--fp16", default="", help="comma-separated models to convert to half precision (inputs and outputs "
                    "stay float), e.g. encoder,mem_attention")
    a = ap.parse_args()
    sys.path.insert(0, os.path.abspath(a.repo))
    from sam2.build_sam import build_sam2_video_predictor
    from sam2.modeling.sam2_utils import get_1d_sine_pe
    from sam2.modeling.position_encoding import compute_axial_cis

    m = build_sam2_video_predictor(a.cfg, a.ckpt, device="cpu")
    m.eval()
    os.makedirs(a.out, exist_ok=True)

    class Enc(nn.Module):
        def __init__(s):
            super().__init__()
            s.m = m

        def forward(s, image):
            out = s.m.forward_image(image)
            fpn, pos = out["backbone_fpn"], out["vision_pos_enc"]
            return fpn[2], pos[2], fpn[0], fpn[1]

    class Dec(nn.Module):
        def __init__(s, multi):
            super().__init__()
            s.m, s.multi = m, multi

        def forward(s, pix, hr0, hr1, coords, labels, mask_in, has_mask):
            pe = s.m.sam_prompt_encoder
            sparse = pe._embed_points(coords, labels, pad=True)
            no_mask = pe.no_mask_embed.weight.reshape(1, -1, 1, 1).expand(1, -1, 64, 64)
            dense = has_mask.reshape(1, 1, 1, 1) * pe._embed_masks(mask_in) + (1 - has_mask.reshape(1, 1, 1, 1)) * no_mask
            masks, ious, tokens, score = s.m.sam_mask_decoder(
                image_embeddings=pix,
                image_pe=pe.get_dense_pe(),
                sparse_prompt_embeddings=sparse,
                dense_prompt_embeddings=dense,
                multimask_output=s.multi,
                repeat_image=False,
                high_res_features=[hr0, hr1],
            )
            ptrs = s.m.obj_ptr_proj(tokens)
            lam = (score > 0).float().reshape(1, 1, 1)
            ptrs = lam * ptrs + (1 - lam) * s.m.no_obj_ptr.reshape(1, 1, -1)
            return masks, ious, ptrs, score

    class MemEnc(nn.Module):
        def __init__(s):
            super().__init__()
            s.m = m

        def forward(s, pix, mask, score, from_pts):
            high = F.interpolate(mask, size=(1024, 1024), mode="bilinear", align_corners=False)
            fp = from_pts.reshape(1, 1, 1, 1)
            mm = fp * (high > 0).float() + (1 - fp) * torch.sigmoid(high)
            mm = mm * s.m.sigmoid_scale_for_mem_enc + s.m.sigmoid_bias_for_mem_enc
            out = s.m.memory_encoder(pix, mm, skip_mask_sigmoid=True)
            feat, pos = out["vision_features"], out["vision_pos_enc"][-1]
            noobj = 1 - (score > 0).float().reshape(1, 1, 1, 1)
            feat = feat + noobj * s.m.no_obj_embed_spatial.reshape(1, -1, 1, 1)
            return feat, pos

    class MaskDown(nn.Module):
        def __init__(s):
            super().__init__()
            s.m = m

        def forward(s, mask):
            return s.m.mask_downsample(mask)

    class MemAttn(nn.Module):
        def __init__(s):
            super().__init__()
            s.m = m
            fc = compute_axial_cis(dim=256, end_x=64, end_y=64, theta=10000.0)  # [4096, 128] complex
            s.register_buffer("cos", fc.real.float().contiguous())
            s.register_buffer("sin", fc.imag.float().contiguous())

        def rope(s, x):  # x [1, R*4096, 256]: each run of 4096 tokens gets the same rotation
            x = x.reshape(1, -1, 4096, 128, 2)
            x0, x1 = x[..., 0], x[..., 1]
            o0 = x0 * s.cos - x1 * s.sin
            o1 = x0 * s.sin + x1 * s.cos
            return torch.stack([o0, o1], dim=-1).reshape(1, -1, 256)

        def forward(s, feat, pos, mem, mem_pos, mem_tidx, ptr, ptr_t):
            mm = s.m
            ma = mm.memory_attention
            x = feat.flatten(2).transpose(1, 2)  # [1, 4096, 256]
            qp = pos.flatten(2).transpose(1, 2)
            if ma.pos_enc_at_input:
                x = x + 0.1 * qp
            sp = mem.flatten(2).transpose(1, 2).reshape(1, -1, 64)  # [1, Nm*4096, 64]
            tp = mm.maskmem_tpos_enc.reshape(-1, 64)[mem_tidx]  # [Nm, 64]
            spp = (mem_pos.flatten(2).transpose(1, 2) + tp.unsqueeze(1)).reshape(1, -1, 64)
            pe = get_1d_sine_pe(ptr_t, dim=256)
            pe = mm.obj_ptr_tpos_proj(pe)  # [P, 64]
            pt = ptr.reshape(1, -1, 64)  # each pointer split in 4 tokens of 64
            ptp = pe.repeat_interleave(4, dim=0).reshape(1, -1, 64)
            for layer in ma.layers:
                # self attention (rotary on q and k)
                t2 = layer.norm1(x)
                sa = layer.self_attn
                q = s.rope(sa.q_proj(t2))
                k = s.rope(sa.k_proj(t2))
                v = sa.v_proj(t2)
                o = F.scaled_dot_product_attention(q.unsqueeze(1), k.unsqueeze(1), v.unsqueeze(1)).squeeze(1)
                x = x + sa.out_proj(o)
                # cross attention: keys with their positions; rotary on q and on the spatial keys, not the pointers
                t2 = layer.norm2(x)
                ca = layer.cross_attn_image
                q = s.rope(ca.q_proj(t2))
                ks = s.rope(ca.k_proj(sp + spp))
                kp = ca.k_proj(pt + ptp)
                k = torch.cat([ks, kp], dim=1)
                v = torch.cat([ca.v_proj(sp), ca.v_proj(pt)], dim=1)
                o = F.scaled_dot_product_attention(q.unsqueeze(1), k.unsqueeze(1), v.unsqueeze(1)).squeeze(1)
                x = x + ca.out_proj(o)
                # MLP
                t2 = layer.norm3(x)
                x = x + layer.linear2(layer.activation(layer.linear1(t2)))
            x = ma.norm(x)
            return x.transpose(1, 2).reshape(1, 256, 64, 64)

    torch.manual_seed(0)
    img = torch.randn(1, 3, 1024, 1024)
    with torch.no_grad():
        feat, pos, hr0, hr1 = Enc()(img)
    coords = torch.tensor([[[300.0, 400.0], [700.0, 800.0]]])
    labels = torch.tensor([[2.0, 3.0]])
    mask_in = torch.zeros(1, 1, 256, 256)
    has_mask = torch.zeros(1)

    def export(mod, args, name, inames, onames, dyn=None):
        path = os.path.join(a.out, name)
        torch.onnx.export(mod, args, path, input_names=inames, output_names=onames, opset_version=a.opset,
                          dynamic_axes=dyn or {}, do_constant_folding=True, dynamo=False)
        print("exportado", name, "%.1f MB" % (os.path.getsize(path) / 1e6))
        m.eval()  # the exporter puts the wrapper (and so the model) back in training mode
        return path

    with torch.no_grad():
        export(Enc(), (img,), "sam2_encoder.onnx", ["image"], ["feat", "pos", "hr0", "hr1"])
        dyn_pts = {"coords": {1: "N"}, "labels": {1: "N"}}
        for multi, name in ((True, "sam2_decoder_multi.onnx"), (False, "sam2_decoder_single.onnx")):
            export(Dec(multi), (feat, hr0, hr1, coords, labels, mask_in, has_mask), name,
                   ["pix", "hr0", "hr1", "coords", "labels", "mask_in", "has_mask"], ["masks", "ious", "ptrs", "score"],
                   dyn_pts)
        score = torch.tensor([[3.0]])
        lowm = torch.randn(1, 1, 256, 256)
        export(MemEnc(), (feat, lowm, score, torch.ones(1)), "sam2_mem_encoder.onnx",
               ["pix", "mask", "score", "from_pts"], ["mem", "mem_pos"])
        export(MaskDown(), (torch.rand(1, 1, 1024, 1024),), "sam2_mask_down.onnx", ["mask"], ["out"])
        mem, mem_pos = MemEnc()(feat, lowm, score, torch.ones(1))
        mem3 = torch.cat([mem, mem * 0.5, mem * -0.3], 0)
        memp3 = mem_pos.repeat(3, 1, 1, 1)
        tidx = torch.tensor([6, 0, 1], dtype=torch.int64)
        ptr = torch.randn(2, 256)
        ptr_t = torch.tensor([0.0, 1.0 / 15.0])
        export(MemAttn(), (feat, pos, mem3, memp3, tidx, ptr, ptr_t), "sam2_mem_attention.onnx",
               ["feat", "pos", "mem", "mem_pos", "mem_tidx", "ptr", "ptr_t"], ["pix"],
               {"mem": {0: "Nm"}, "mem_pos": {0: "Nm"}, "mem_tidx": {0: "Nm"}, "ptr": {0: "P"}, "ptr_t": {0: "P"}})

    for name in [n for n in a.fp16.split(",") if n]:
        # half precision: the weights and the math in fp16, the graph's inputs and outputs in fp32 (onnxconverter-common)
        import onnx
        from onnxconverter_common import float16
        path = os.path.join(a.out, "sam2_%s.onnx" % name)
        mdl = float16.convert_float_to_float16(onnx.load(path), keep_io_types=True)
        onnx.save(mdl, path)
        print("fp16", name, "%.1f MB" % (os.path.getsize(path) / 1e6))

    with open(os.path.join(a.out, "sam2_model.txt"), "w", encoding="utf-8") as f:
        size = {"t": "tiny", "s": "small", "b+": "base plus", "l": "large"}.get(os.path.basename(a.cfg).split("_")[-1][:-5], "")
        f.write("SAM 2.1 Hiera %s\n" % size)
    with open(os.path.join(a.out, "sam2_consts.bin"), "wb") as f:
        v = m.no_mem_embed.detach().reshape(-1).float().tolist()
        f.write(b"TLSAM2C1")
        f.write(struct.pack("<I", len(v)))
        f.write(struct.pack("<%df" % len(v), *v))

    if not a.check:
        return
    m.eval()
    # --- checks: each model against the official modules (and the rewritten attention against the official one)
    import numpy as np
    import onnxruntime as ort

    def run(name, feeds):
        s = ort.InferenceSession(os.path.join(a.out, name), providers=["CPUExecutionProvider"])
        return s.run(None, {k: v.numpy() if torch.is_tensor(v) else v for k, v in feeds.items()})

    def diff(x, y):
        return float(np.max(np.abs(np.asarray(x) - (y.numpy() if torch.is_tensor(y) else y))))

    with torch.no_grad():
        o = run("sam2_encoder.onnx", {"image": img})
        print("encoder: max diff", max(diff(o[i], t) for i, t in enumerate((feat, pos, hr0, hr1))))
        for multi, name in ((True, "sam2_decoder_multi.onnx"), (False, "sam2_decoder_single.onnx")):
            o = run(name, {"pix": feat, "hr0": hr0, "hr1": hr1, "coords": coords, "labels": labels,
                           "mask_in": mask_in, "has_mask": has_mask})
            pts = {"point_coords": coords, "point_labels": labels.int()}
            ref = m._forward_sam_heads(feat, point_inputs=pts, mask_inputs=None, high_res_features=[hr0, hr1],
                                       multimask_output=multi)
            low, ious = ref[0], ref[2]
            bi = int(torch.argmax(ious, -1)) if multi else 0
            # the official keeps the masks only where the object appears (NO_OBJ_SCORE elsewhere)
            print(name, ": masks", diff(o[0], low) if float(o[3].reshape(-1)[0]) > 0 else "(sem objeto)", "ious",
                  diff(o[1], ious), "ptr", diff(o[2][:, bi], ref[5]), "score", diff(o[3], ref[6]))
        hi = F.interpolate(lowm, size=(1024, 1024), mode="bilinear", align_corners=False)
        rf, rp = m._encode_new_memory([feat.flatten(2).permute(2, 0, 1)], [(64, 64)], hi, score, True)
        o = run("sam2_mem_encoder.onnx", {"pix": feat, "mask": lowm, "score": score, "from_pts": np.ones(1, np.float32)})
        print("mem_encoder: feat", diff(o[0], rf), "pos", diff(o[1], rp[-1]))
        # attention: the official path (complex RoPE, num_obj_ptr_tokens) on the same memory
        sp = mem3.flatten(2).permute(2, 0, 1)  # per frame [4096,1,64]
        mlist, plist = [], []
        for i in range(3):
            mlist.append(mem3[i:i + 1].flatten(2).permute(2, 0, 1))
            plist.append(memp3[i:i + 1].flatten(2).permute(2, 0, 1) + m.maskmem_tpos_enc[int(tidx[i])])
        pe = m.obj_ptr_tpos_proj(get_1d_sine_pe(ptr_t, dim=256)).unsqueeze(1)
        op = ptr.reshape(-1, 1, 4, 64).permute(0, 2, 1, 3).flatten(0, 1)
        opp = pe.repeat_interleave(4, dim=0)
        memory = torch.cat(mlist + [op], 0)
        mpos = torch.cat(plist + [opp], 0)
        ref = m.memory_attention(curr=[feat.flatten(2).permute(2, 0, 1)], curr_pos=[pos.flatten(2).permute(2, 0, 1)],
                                 memory=memory, memory_pos=mpos, num_obj_ptr_tokens=op.shape[0])
        ref = ref.permute(1, 2, 0).reshape(1, 256, 64, 64)
        o = run("sam2_mem_attention.onnx", {"feat": feat, "pos": pos, "mem": mem3, "mem_pos": memp3, "mem_tidx": tidx.numpy(),
                                            "ptr": ptr, "ptr_t": ptr_t})
        tm = MemAttn()(feat, pos, mem3, memp3, tidx, ptr, ptr_t)
        print("mem_attention: onnx x oficial", diff(o[0], ref), "torch x oficial", diff(tm, ref), "onnx x torch", diff(o[0], tm),
              "(escala", float(ref.abs().max()), ")")
        # the memory encoder with soft masks (binarized random logits flip at 0 with any rounding)
        rf, rp = m._encode_new_memory([feat.flatten(2).permute(2, 0, 1)], [(64, 64)], hi, score, False)
        o = run("sam2_mem_encoder.onnx", {"pix": feat, "mask": lowm, "score": score, "from_pts": np.zeros(1, np.float32)})
        print("mem_encoder (sigmoide): feat", diff(o[0], rf))
        for multi, name in ((True, "sam2_decoder_multi.onnx"), (False, "sam2_decoder_single.onnx")):
            td = Dec(multi)(feat, hr0, hr1, coords, labels, mask_in, has_mask)
            o = run(name, {"pix": feat, "hr0": hr0, "hr1": hr1, "coords": coords, "labels": labels, "mask_in": mask_in, "has_mask": has_mask})
            print(name, "onnx x torch", diff(o[0], td[0]), "torch masks", tuple(td[0].shape))


if __name__ == "__main__":
    main()
