# Marigold IID-appearance v1-1 (ETH Zurich PRS: prs-eth/marigold-iid-appearance-v1-1; code Apache 2.0, weights
# CreativeML Open RAIL++-M) to the three ONNX files the key's PBR maps run (src/key_pbr.c), on the user's machine:
#   marigold_iid_vae_encoder.onnx   image [1,3,H,W] in [-1, 1]            -> latent [1,4,H/8,W/8] (the mean, scaled)
#   marigold_iid_unet.onnx          sample [1,12,h,w], timestep [1] (float) -> v [1,8,h,w]  (the empty prompt baked in)
#   marigold_iid_vae_decoder.onnx   latent [1,4,h,w]                        -> image [1,3,8h,8w] in [0, 1]
# The UNet in fp16 (~1.7 GB, traced in half precision: a float16 conversion of the fp32 graph broke the timestep's
# embedding; --fp32 keeps it in fp32 with its weights in a .data file), the VAE in fp32. Everything else (the DDIM steps
# of the trailing v-prediction schedule with zero terminal SNR, the padding, the resizing) is done by the app, as
# diffusers' MarigoldIntrinsicsPipeline does it.
# The official files are downloaded from Hugging Face at a pinned commit and their SHA-256 checked (the LFS hashes).
# Run by tools/fetch_marigold.ps1 in its venv (torch CPU, diffusers, transformers, onnx, onnxruntime).
#   python marigold_export.py <out folder> [--fp32] [--only-unet]
#   python marigold_export.py --ref <folder> --models <folder>   the reference of tlender_tests key-pbr-ref: diffusers'
#       pipeline on <folder>/pbr_ref_rgb.png with the app's noise (<folder>/pbr_ref_noise.f32) and steps, its albedo and
#       material into pbr_ref_torch.f32, compared with the app's (pbr_ref_app.f32); with --models also the ONNX files
#       through onnxruntime (pbr_ref_onnx.f32).
import argparse
import hashlib
import os
import sys

import numpy as np
import torch

REPO = "prs-eth/marigold-iid-appearance-v1-1"
REVISION = "e7280a0a0fc5a0df0b36050882b3d8b77da22fd9"  # pinned (model card: CreativeML Open RAIL++-M)
FILES = {  # the files taken, and the SHA-256 of the big ones (Hugging Face's LFS hashes at that commit)
    "model_index.json": None,
    "scheduler/scheduler_config.json": None,
    "text_encoder/config.json": None,
    "text_encoder/model.fp16.safetensors": "bc1827c465450322616f06dea41596eac7d493f4e95904dcb51f0fc745c4e13f",
    "tokenizer/merges.txt": None,
    "tokenizer/special_tokens_map.json": None,
    "tokenizer/tokenizer_config.json": None,
    "tokenizer/vocab.json": None,
    "unet/config.json": None,
    "unet/diffusion_pytorch_model.fp16.safetensors": "6c7ab00d751edc8ac26a56d6d5bdcef600f2577b7ec708bea9cbac3fb12eda39",
    "vae/config.json": None,
    "vae/diffusion_pytorch_model.fp16.safetensors": "3e4c08995484ee61270175e9e7a072b66a6e4eeb5f0c266667fe1f45b90daf9a",
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""):
            h.update(b)
    return h.hexdigest()


def fetch():
    from huggingface_hub import hf_hub_download

    root = None
    for name, want in FILES.items():
        p = hf_hub_download(REPO, name, revision=REVISION)
        if want:
            got = sha256(p)
            if got != want:
                sys.exit(f"{name}: SHA-256 {got}, expected {want}")
            print(f"{name}: SHA-256 ok")
        root = p[: -len(name)].rstrip("/\\")
    return root


def load(root):
    from diffusers import MarigoldIntrinsicsPipeline

    pipe = MarigoldIntrinsicsPipeline.from_pretrained(root, variant="fp16", torch_dtype=torch.float32)
    pipe.set_progress_bar_config(disable=True)
    return pipe


class Encoder(torch.nn.Module):
    def __init__(self, vae):
        super().__init__()
        self.vae = vae

    def forward(self, image):
        moments = self.vae.quant_conv(self.vae.encoder(image))
        return moments[:, :4] * self.vae.config.scaling_factor  # latent_dist.mode() = the mean


class Decoder(torch.nn.Module):
    def __init__(self, vae):
        super().__init__()
        self.vae = vae

    def forward(self, latent):
        x = self.vae.decode(latent / self.vae.config.scaling_factor, return_dict=False)[0]
        return (torch.clamp(x, -1.0, 1.0) + 1.0) * 0.5


class Unet(torch.nn.Module):
    # fp32 in and out; inside in the UNet's own dtype (fp16: traced in half precision, so the timestep's embedding keeps
    # diffusers' own casts)
    def __init__(self, unet, text):
        super().__init__()
        self.unet = unet
        self.register_buffer("text", text.to(unet.dtype))

    def forward(self, sample, timestep):
        v = self.unet(sample.to(self.unet.dtype), timestep, encoder_hidden_states=self.text, return_dict=False)[0]
        return v.float()


def empty_text(pipe):
    t = pipe.tokenizer("", padding="do_not_pad", max_length=pipe.tokenizer.model_max_length, truncation=True,
                       return_tensors="pt")
    with torch.no_grad():
        return pipe.text_encoder(t.input_ids)[0]  # [1,2,1024]


def export(out, fp32, only_unet=False):
    os.makedirs(out, exist_ok=True)
    pipe = load(fetch())
    vae, unet = pipe.vae.eval(), pipe.unet.eval()
    H, W = 256, 320
    with torch.no_grad():
        if not only_unet:
            torch.onnx.export(Encoder(vae), (torch.zeros(1, 3, H, W),),
                              os.path.join(out, "marigold_iid_vae_encoder.onnx"), input_names=["image"],
                              output_names=["latent"], opset_version=17, dynamo=False,
                              dynamic_axes={"image": {2: "height", 3: "width"}, "latent": {2: "h", 3: "w"}})
            print("VAE encoder: ok")
            torch.onnx.export(Decoder(vae), (torch.zeros(1, 4, H // 8, W // 8),),
                              os.path.join(out, "marigold_iid_vae_decoder.onnx"), input_names=["latent"],
                              output_names=["image"], opset_version=17, dynamo=False,
                              dynamic_axes={"latent": {2: "height", 3: "width"}, "image": {2: "h", 3: "w"}})
            print("VAE decoder: ok")
        text = empty_text(pipe)
        dst = os.path.join(out, "marigold_iid_unet.onnx")
        args = (torch.zeros(1, 12, H // 8, W // 8), torch.tensor([999.0]))
        names = dict(input_names=["sample", "timestep"], output_names=["v"], opset_version=17, dynamo=False,
                     dynamic_axes={"sample": {2: "height", 3: "width"}, "v": {2: "h", 3: "w"}})
        if fp32:
            import onnx

            tmp = os.path.join(out, "unet_fp32_tmp")
            os.makedirs(tmp, exist_ok=True)
            p32 = os.path.join(tmp, "marigold_iid_unet.onnx")
            torch.onnx.export(Unet(unet, text), args, p32, **names)
            m = onnx.load(p32, load_external_data=True)
            onnx.save(m, dst, save_as_external_data=True, all_tensors_to_one_file=True,
                      location="marigold_iid_unet.onnx.data")
            import shutil

            shutil.rmtree(tmp, ignore_errors=True)
        else:
            torch.onnx.export(Unet(unet.half(), text), args, dst, **names)
        print("UNet: ok")
    import onnxruntime as ort

    s = ort.InferenceSession(os.path.join(out, "marigold_iid_unet.onnx"), providers=["CPUExecutionProvider"])
    v = s.run(None, {"sample": np.zeros((1, 12, 8, 8), np.float32), "timestep": np.array([999.0], np.float32)})[0]
    print("UNet runs:", v.shape, float(np.abs(v).mean()))
    for f in sorted(os.listdir(out)):
        print(f, os.path.getsize(os.path.join(out, f)))


def reference(folder, models):
    from PIL import Image

    meta = dict(l.split("=") for l in open(os.path.join(folder, "pbr_ref_meta.txt")).read().split())
    steps, side = int(meta["steps"]), int(meta["side"])
    h, w = int(meta["lh"]), int(meta["lw"])
    noise = np.fromfile(os.path.join(folder, "pbr_ref_noise.f32"), dtype=np.float32).reshape(1, 8, h, w)
    img = Image.open(os.path.join(folder, "pbr_ref_rgb.png")).convert("RGB")
    pipe = load(fetch())
    with torch.no_grad():
        r = pipe(img, num_inference_steps=steps, processing_resolution=side, ensemble_size=1,
                 latents=torch.from_numpy(noise), output_type="np", match_input_resolution=True)
    pred = np.asarray(r.prediction, dtype=np.float32)  # [2,H,W,3]: albedo, material
    pred.tofile(os.path.join(folder, "pbr_ref_torch.f32"))
    print("torch:", pred.shape, "albedo mean", pred[0].mean(), "material mean", pred[1].reshape(-1, 3).mean(0))
    app_path = os.path.join(folder, "pbr_ref_app.f32")
    if os.path.exists(app_path):  # the app's (tlender_tests key-pbr-ref): albedo, then roughness / metallic
        app = np.fromfile(app_path, dtype=np.float32).reshape(pred.shape)
        da, dm = np.abs(app[0] - pred[0]), np.abs(app[1][..., :2] - pred[1][..., :2])
        print("app vs torch: albedo mean %.5f max %.4f, roughness/metallic mean %.5f max %.4f" %
              (da.mean(), da.max(), dm.mean(), dm.max()))
    if models:  # the same steps through the ONNX files (onnxruntime, CPU), at the processing size
        import onnxruntime as ort

        so = ort.SessionOptions()
        enc = ort.InferenceSession(os.path.join(models, "marigold_iid_vae_encoder.onnx"), so, providers=["CPUExecutionProvider"])
        une = ort.InferenceSession(os.path.join(models, "marigold_iid_unet.onnx"), so, providers=["CPUExecutionProvider"])
        dec = ort.InferenceSession(os.path.join(models, "marigold_iid_vae_decoder.onnx"), so, providers=["CPUExecutionProvider"])
        x, padding, _ = pipe.image_processor.preprocess(img, side, "bilinear", "cpu", torch.float32)
        lat = enc.run(None, {"image": x.numpy()})[0]
        sch = pipe.scheduler
        sch.set_timesteps(steps)
        z = torch.from_numpy(noise)
        for t in sch.timesteps:
            v = une.run(None, {"sample": np.concatenate([lat, z.numpy()], 1), "timestep": np.array([float(t)], np.float32)})[0]
            z = sch.step(torch.from_numpy(v), t, z).prev_sample
        outs = []
        for k in range(2):
            im = torch.from_numpy(dec.run(None, {"latent": z[:, 4 * k:4 * k + 4].numpy()})[0])
            im = pipe.image_processor.unpad_image(im, padding)
            im = pipe.image_processor.resize_antialias(im, (img.height, img.width), "bilinear", is_aa=False)
            outs.append(im[0].permute(1, 2, 0).numpy())
        o = np.stack(outs).astype(np.float32)
        o.tofile(os.path.join(folder, "pbr_ref_onnx.f32"))
        print("onnx vs torch: mean", np.abs(o - pred).mean(), "max", np.abs(o - pred).max())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default="")
    ap.add_argument("--fp32", action="store_true")
    ap.add_argument("--only-unet", action="store_true")
    ap.add_argument("--ref", default="")
    ap.add_argument("--models", default="")
    a = ap.parse_args()
    torch.manual_seed(0)
    if a.ref:
        reference(a.ref, a.models)
    elif a.out:
        export(a.out, a.fp32, a.only_unet)
    else:
        ap.error("the output folder (or --ref)")


if __name__ == "__main__":
    main()
