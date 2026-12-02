"""A one-camera motion against a reference motion of the same take (the two-camera solve: its error is ~2 cm), both as
mocap-video's motion.csv (t, then per joint x y z conf, the bench's 27 joints, Z up).

    python tools/mocap_vs_truth.py <truth motion.csv> <motion.csv> [--offset s] [--label name] [--joints arms|all]

--offset: added to the tested motion's times to put them on the truth's clock (a FlowHMR/RGB MoCap file starts at the
video's first frame: the webcam's sync offset from cams.csv). The tested motion is aligned to the truth once for the
whole take (rotation, translation and scale: the worlds and the actor's size differ), then:
  MPJPE mundo     after that one alignment (where the body is in the room: the depth and the drift count)
  MPJPE raiz      each frame's joints from its hips (the pose and the body's turn)
  PA-MPJPE        each frame aligned on its own (the pose only)
  tremor          the mean |second difference| of the joints (mm per frame^2, at the tested motion's rate)
  atraso          the time shift (ms) that best matches the joints' speeds (positive: the tested motion is late)
Only the truth's joints with confidence > 0.5 count (the parts both cameras saw).
"""
import argparse
import numpy as np

NAMES = ["HIPS", "SPINE", "CHEST", "UPPER_CHEST", "NECK", "HEAD", "HEAD_TOP", "L_SHOULDER", "L_UPPER_ARM", "L_LOWER_ARM",
         "L_HAND", "L_HAND_TIP", "R_SHOULDER", "R_UPPER_ARM", "R_LOWER_ARM", "R_HAND", "R_HAND_TIP", "L_UPPER_LEG",
         "L_LOWER_LEG", "L_FOOT", "L_TOES", "L_TOE_TIP", "R_UPPER_LEG", "R_LOWER_LEG", "R_FOOT", "R_TOES", "R_TOE_TIP"]
ARMS = [0, 2, 3, 4, 5, 8, 9, 10, 13, 14, 15, 17, 22]


def load(path):
    d = np.loadtxt(path, delimiter=",", ndmin=2)
    t = d[:, 0]
    p = d[:, 1:].reshape(len(t), -1, 4)[:, :27]
    return t, p[..., :3], p[..., 3]


def sample(t, X, tq):
    i = np.clip(np.searchsorted(t, tq) - 1, 0, len(t) - 2)
    a = np.clip((tq - t[i]) / np.maximum(t[i + 1] - t[i], 1e-9), 0, 1)
    return X[i] * (1 - a)[:, None, None] + X[i + 1] * a[:, None, None]


def procrustes(A, B, w=None):
    """s, R, t with s R A + t ~ B (rows are points)."""
    if w is None:
        w = np.ones(len(A))
    w = w / w.sum()
    ma, mb = (A * w[:, None]).sum(0), (B * w[:, None]).sum(0)
    A0, B0 = A - ma, B - mb
    H = (A0 * w[:, None]).T @ B0
    U, S, Vt = np.linalg.svd(H)
    D = np.eye(3)
    D[2, 2] = np.sign(np.linalg.det(Vt.T @ U.T))
    R = Vt.T @ D @ U.T
    s = (S * np.diag(D)).sum() / max((w[:, None] * A0 ** 2).sum(), 1e-12)
    return s, R, mb - s * R @ ma


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("truth")
    ap.add_argument("test")
    ap.add_argument("--offset", type=float, default=0.0)
    ap.add_argument("--label", default="")
    ap.add_argument("--joints", choices=["arms", "all"], default="arms")
    a = ap.parse_args()
    tt, XT, CT = load(a.truth)
    ts, XS, _ = load(a.test)
    ts = ts + a.offset
    keep = (ts >= tt[0]) & (ts <= tt[-1])
    ts, XS = ts[keep], XS[keep]
    XTs = sample(tt, XT, ts)
    CTs = sample(tt, CT[..., None].repeat(3, -1), ts)[..., 0]
    js = ARMS if a.joints == "arms" else list(range(27))
    mask = CTs[:, js] > 0.5
    # one alignment for the whole take
    A = XS[:, js][mask]
    B = XTs[:, js][mask]
    s, R, tr = procrustes(A, B)
    XA = s * np.einsum("ij,fkj->fki", R, XS) + tr
    e_world = np.linalg.norm(XA[:, js] - XTs[:, js], axis=-1)[mask]
    rel_s = XA[:, js] - XA[:, :1]
    rel_t = XTs[:, js] - XTs[:, :1]
    e_root = np.linalg.norm(rel_s - rel_t, axis=-1)[mask]
    pa = []
    for f in range(len(ts)):
        m = mask[f]
        if m.sum() < 4:
            continue
        s2, R2, t2 = procrustes(XS[f, js][m], XTs[f, js][m])
        pa.append(np.linalg.norm(s2 * XS[f, js][m] @ R2.T + t2 - XTs[f, js][m], axis=-1).mean())
    rate = 1.0 / np.median(np.diff(ts))
    jit = np.linalg.norm(XS[2:] - 2 * XS[1:-1] + XS[:-2], axis=-1)[:, js].mean() * 1000
    # lag: the joints' speed against the truth's, shifted
    vs = np.linalg.norm(np.diff(XA[:, js], axis=0), axis=-1).mean(1)
    vt = np.linalg.norm(np.diff(XTs[:, js], axis=0), axis=-1).mean(1)
    best, lag = -1e9, 0
    for k in range(-int(0.3 * rate), int(0.3 * rate) + 1):
        a1, b1 = (vs[k:], vt[:len(vt) - k]) if k >= 0 else (vs[:k], vt[-k:])
        if len(a1) > 10:
            c = np.corrcoef(a1, b1)[0, 1]
            if c > best:
                best, lag = c, k
    per = np.zeros(len(js))
    for i, j in enumerate(js):
        mj = mask[:, i]
        per[i] = np.linalg.norm(XA[mj, j] - XTs[mj, j], axis=-1).mean() * 1000 if mj.any() else np.nan
    worst = np.argsort(-np.nan_to_num(per))[:4]
    print(f"{a.label or a.test}: {len(ts)} quadros, escala {s:.3f} | MPJPE mundo {1000 * e_world.mean():.1f} mm, raiz "
          f"{1000 * e_root.mean():.1f} mm, PA {1000 * np.mean(pa):.1f} mm | tremor {jit:.2f} mm/q² | atraso "
          f"{1000 * lag / rate:+.0f} ms | piores: " + ", ".join(f"{NAMES[js[i]]} {per[i]:.0f}" for i in worst))


if __name__ == "__main__":
    main()
