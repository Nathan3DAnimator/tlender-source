"""Tremor and spin metrics of a Tlender motion.csv (t, then per joint x y z conf), MBJ order."""
import sys, numpy as np
J = ["HIPS","SPINE","CHEST","UPPER_CHEST","NECK","HEAD","HEAD_TOP","L_SHOULDER","L_UPPER_ARM","L_LOWER_ARM","L_HAND","L_HAND_TIP",
     "R_SHOULDER","R_UPPER_ARM","R_LOWER_ARM","R_HAND","R_HAND_TIP","L_UPPER_LEG","L_LOWER_LEG","L_FOOT","L_TOES","L_TOE_TIP",
     "R_UPPER_LEG","R_LOWER_LEG","R_FOOT","R_TOES","R_TOE_TIP"]
def load(path):
    d = np.loadtxt(path, delimiter=",")
    t = d[:, 0]; n = (d.shape[1] - 1) // 4
    p = d[:, 1:].reshape(len(t), n, 4)
    return t, p[..., :3], p[..., 3]
def report(path, label):
    t, X, C = load(path)
    rate = 1.0 / np.median(np.diff(t))
    acc = X[2:] - 2 * X[1:-1] + X[:-2]                      # m / frame^2
    jit = np.linalg.norm(acc, axis=-1) * 1000               # mm / frame^2 per joint
    vel = np.linalg.norm(np.diff(X, axis=0), axis=-1) * rate  # m/s
    hips = X[:, 0]
    path_len = np.sum(np.linalg.norm(np.diff(hips, axis=0), axis=-1))
    # the pelvis yaw from the hips' left vector (L_UPPER_LEG - R_UPPER_LEG) on the floor
    left = X[:, 17, :2] - X[:, 22, :2]
    yaw = np.unwrap(np.arctan2(left[:, 1], left[:, 0]))
    yaw_rate = np.abs(np.diff(yaw)) * rate * 180 / np.pi
    sh = X[:, 8, :2] - X[:, 13, :2]
    syaw = np.unwrap(np.arctan2(sh[:, 1], sh[:, 0])); syaw_rate = np.abs(np.diff(syaw)) * rate * 180 / np.pi
    n = len(J) if X.shape[1] >= len(J) else X.shape[1]
    print(f"{label}: {len(t)} quadros a {rate:.0f} Hz, {t[-1]-t[0]:.1f} s")
    print(f"  tremor (|2a dif| media) {jit.mean():.2f} mm/q2, mediana {np.median(jit):.2f}, p95 {np.percentile(jit,95):.2f}")
    worst = np.argsort(-jit.mean(0))[:6]
    print("  juntas que mais tremem: " + ", ".join(f"{J[j]} {jit[:, j].mean():.2f}" for j in worst if j < n))
    print(f"  quadril: caminho total {path_len:.2f} m, altura {hips[:,2].min():.2f}..{hips[:,2].max():.2f}")
    print(f"  giro do quadril > 360 graus/s: {int((yaw_rate>360).sum())} quadros, max {yaw_rate.max():.0f}; giro total {np.abs(np.diff(yaw)).sum()*180/np.pi:.0f} graus")
    print(f"  giro dos ombros > 360 graus/s: {int((syaw_rate>360).sum())} quadros, max {syaw_rate.max():.0f}; giro total {np.abs(np.diff(syaw)).sum()*180/np.pi:.0f} graus")
    hand = np.maximum(vel[:, 10], vel[:, 15])
    print(f"  maior velocidade de mao {hand.max():.1f} m/s, estalos > 6 m/s: {int((hand>6).sum())} quadros")
    # flicker: sign changes of the velocity of each joint between consecutive frames (zig-zag), per second
    v = np.diff(X, axis=0); zz = np.sum(v[1:] * v[:-1], axis=-1) < 0
    print(f"  zigue-zague (inversao de velocidade) {zz.mean()*100:.1f}% das juntas-quadros")
for p in sys.argv[1:]:
    report(p, p)
