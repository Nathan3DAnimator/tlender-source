"""O que a aba Mocap do Tlender mostra sobre o vídeo e usa no "Ajustar à imagem" (plano RG4), lido com o código do RGB MoCap.

    <home>/runtime/python.exe -I -X utf8 -u -B <home>/_tlender/tlender_view.py --project <pasta do modelo>
        [--keypoints <saída.npz>] [--camera <saída.json>]

--keypoints: os pontos 2D que o próprio RGB MoCap já calculou para o projeto, num `.npz` que o Tlender lê sem Python:
  `points` (quadros x N x 3: x, y, confiança, pixels do `input.mp4` do projeto), `layout` ("coco63": o COCO-WholeBody
  sem o rosto, os 23 primeiros = corpo e pés), `boxes` (quadros x 4, a caixa do rastreio) e `observed` (quadros).
  Hoje vem do ExMR (`exmr_keypoints.pt`, Sapiens2); outro modelo grava só as caixas (`points` vazio).
--camera: a câmera que a "Camera Preview" do app dele usa (`mocap.camera_tracks.load`, sem mudanças): por câmera `K`,
  `size`, `matrices` (mundo -> câmera, 4x4 por quadro ou uma só; o mundo do resultado, Y para cima; a câmera do OpenCV:
  x à direita, y para baixo, z para a frente), `start`, `fps`, a nota e se é parada.

Imprime uma linha `@@MOCAP@@{"type": "complete", ...}` (ou `failed`) como os workers dele.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from _tlender.tlender_run import HOME, environment  # noqa: E402


def emit(kind: str, **values) -> None:
    print('@@MOCAP@@' + json.dumps(dict(type=kind, **values), ensure_ascii=False), flush=True)


def keypoints(project: Path, out: Path) -> dict:
    import numpy as np
    with np.load(project / 'tracking.npz', allow_pickle=False) as t:
        boxes = np.asarray(t['boxes'], np.float32)
        observed = np.asarray(t['observed'], bool) if 'observed' in t.files else np.ones(len(boxes), bool)
    points = np.zeros((0, 0, 3), np.float32)
    layout = ''
    source = project / 'exmr_keypoints.pt'
    if source.is_file():
        import torch
        torch.set_num_threads(1)
        values = torch.load(source, map_location='cpu', weights_only=True)
        points = np.asarray(values.numpy() if hasattr(values, 'numpy') else values, np.float32)
        if points.ndim != 3 or points.shape[2] != 3 or len(points) != len(boxes):
            raise ValueError('exmr_keypoints.pt fora do formato (quadros, 63, 3)')
        layout = 'coco63'
    tmp = out.with_suffix('.tmp.npz')
    np.savez(tmp, points=points, layout=np.array(layout), boxes=boxes, observed=observed)
    tmp.replace(out)
    return dict(frames=len(boxes), layout=layout, points=int(points.shape[1]) if points.ndim == 3 else 0)


def camera(project: Path, out: Path) -> dict:
    import numpy as np
    from mocap import camera_tracks
    data = camera_tracks.load(project)
    if data is None:
        raise ValueError('câmera cancelada')
    cams = []
    for c in data['cameras']:
        cams.append(dict(name=c['name'], K=np.asarray(c['K'], float).tolist(), size=[float(v) for v in c['size']],
                         matrices=np.asarray(c['matrices'], float).reshape(-1, 4, 4).tolist(), start=c['start'],
                         fps=c['fps'], description=c['description']))
    value = dict(version=1, model=data['model'], note=data['note'], warning=data['warning'],
                 static_camera=bool(data['static_camera']), cameras=cams)
    tmp = out.with_suffix('.tmp')
    tmp.write_text(json.dumps(value), encoding='utf-8')
    tmp.replace(out)
    return dict(cameras=len(cams), frames=len(cams[0]['matrices']) if cams else 0, static=value['static_camera'])


def main() -> int:
    environment()
    sys.path.insert(0, str(HOME))
    args = sys.argv[1:]
    opts = {}
    while len(args) >= 2 and args[0].startswith('--'):
        opts[args[0][2:]] = args[1]
        args = args[2:]
    if 'project' not in opts:
        print('uso: tlender_view.py --project <pasta> [--keypoints saída.npz] [--camera saída.json]', file=sys.stderr)
        return 2
    project = Path(opts['project']).resolve()
    done = {}
    errors = []
    if 'keypoints' in opts:
        try:
            done['keypoints'] = keypoints(project, Path(opts['keypoints']))
        except Exception as exc:
            errors.append(f'pontos 2D: {type(exc).__name__}: {exc}')
    if 'camera' in opts:
        try:
            done['camera'] = camera(project, Path(opts['camera']))
        except Exception as exc:
            errors.append(f'câmera: {type(exc).__name__}: {exc}')
    if errors and not done:
        emit('failed', message='; '.join(errors))
        return 1
    emit('complete', stage='tlender_view', output=str(project), done=done, errors=errors)
    return 0


if __name__ == '__main__':
    sys.exit(main())
