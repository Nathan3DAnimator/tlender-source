"""Roda uma etapa do RGB MoCap como o app dele roda (plano RG1/RG2).

Fica na home do motor (montada por `tlender_home.py`) e é chamado pelo Tlender com o Python comum da home:
    <home>/runtime/python.exe -I -X utf8 -u -B <home>/_tlender/tlender_run.py <etapa> [args...]
Monta o mesmo ambiente de `launch_source.py` + `gui.py` (RGB_MOCAP_MANAGED, RGB_MOCAP_DATA, caches na home,
RGB_MOCAP_COMPUTE_MODE), confere se os runtimes instalados batem com este código (o mesmo teste do `launch_source.py`),
acha o comando certo pela própria função do RGB MoCap (`mocap.paths.worker_command`: runtime por etapa, rosto, SAM 3.1,
GEM-X, PromptHMR, MAMMA) e roda o worker com a saída herdada: o Tlender lê as linhas `@@MOCAP@@` direto.

`--command`: só imprime o comando em JSON, sem rodar.
`--check`: confere a instalação e imprime {"ok": ...}.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

HOME = Path(__file__).resolve().parents[1]


def environment() -> None:
    os.environ.pop('PYTHONHOME', None)
    os.environ.pop('PYTHONPATH', None)
    os.environ.update(
        RGB_MOCAP_MANAGED='1', RGB_MOCAP_DATA=str(HOME), PYTHONDONTWRITEBYTECODE='1',
        HF_HOME=str(HOME / 'cache/huggingface'), TORCH_HOME=str(HOME / 'cache/torch'),
        XDG_CACHE_HOME=str(HOME / 'cache'), PYTHONIOENCODING='utf-8', PYTHONUNBUFFERED='1')
    os.environ.setdefault('RGB_MOCAP_COMPUTE_MODE', 'auto')


def check_install() -> None:
    if (HOME / '.setup/git-sync.pending').exists():
        raise RuntimeError('a atualização do RGB MoCap não terminou: rode o install.cmd dele')
    state = json.loads((HOME / '.setup/git-runtime-state.json').read_text(encoding='utf8'))
    for key, path in [('lock_sha256', 'installer/runtime-lock.json'), ('registry_sha256', 'mocap/runtime_registry.py'),
                      ('support_sha256', 'installer/git-support-lock.json'),
                      ('assets_sha256', 'installer/external-assets.json')]:
        if state[key] != hashlib.sha256((HOME / path).read_bytes()).hexdigest():
            raise RuntimeError('os runtimes instalados não batem com o motor do Tlender (' + path + ')')


def info() -> dict:
    """What the Tlender interface shows, read from RGB MoCap's own tables: the motion tools and their stages, the model
    files (ready or not, manual or downloadable) and which files each stage needs."""
    from mocap import models
    from mocap.motion_tools import MOTION_TOOLS
    tools = []
    for key, t in MOTION_TOOLS.items():
        tools.append(dict(key=key, label=t.label, reconstruction=list(t.reconstruction), refinement=list(t.refinement),
                          live=t.live, stages=t.stages(correction=True)))
    out_models = []
    for m in models.MODELS_LIST:
        try:
            ready = bool(models.ready(m))
        except Exception:
            ready = False
        size = 0
        try:
            size = m.path.stat().st_size if m.path.is_file() else 0
        except OSError:
            pass
        out_models.append(dict(key=m.key, name=m.name, relative=m.relative, url=m.url, ready=ready, bytes=size,
                               minimum_bytes=m.minimum_bytes, manual=m.key in models.MANUAL_INSTRUCTIONS,
                               downloadable=bool(m.download_url or m.drive_id or m.url.startswith('https://huggingface.co'))))
    runtimes = {name: (HOME / name / 'python.exe').is_file() or (HOME / name).is_dir()
                for name in ('runtime', 'runtime_exmr', 'runtime_flow', 'runtime_hand', 'runtime_htd', 'runtime_pear',
                             'runtime_mamma', 'runtime_prompthmr', 'runtime_gemx', 'runtime_sam31')}
    # RG3: o gestor de modelos (instruções de cadastro, página, SHA-256, os arquivos de cada modelo de movimento)
    from _tlender import tlender_catalog
    extra = tlender_catalog.extra(models)
    for row in out_models:
        row.update(extra.get(row['key'], {}))
    return dict(ok=True, home=str(HOME), tools=tools, models=out_models,
                stage_requirements={k: list(v) for k, v in models.STAGE_REQUIREMENTS.items()}, runtimes=runtimes,
                workflows=tlender_catalog.workflows())


def main() -> int:
    sys.path.insert(0, str(HOME))
    environment()
    args = sys.argv[1:]
    if len(args) == 4 and args[0] == '--set-json':  # --set-json <project.json> <key> <json value>: atomic, as the app saves
        try:
            from mocap.storage import atomic_json
            path = Path(args[1])
            data = json.loads(path.read_text(encoding='utf-8'))
            data[args[2]] = json.loads(args[3])
            atomic_json(path, data)
            print(json.dumps({'ok': True}))
            return 0
        except Exception as exc:
            print(json.dumps({'ok': False, 'error': f'{type(exc).__name__}: {exc}'}, ensure_ascii=False))
            return 1
    if args and args[0] == '--info':
        try:
            text = json.dumps(info(), ensure_ascii=False)
            if len(args) > 1:  # into a file (the Tlender reads it whole; its line reader keeps short lines)
                Path(args[1]).write_text(text, encoding='utf-8')
                print(json.dumps({'ok': True, 'file': args[1]}, ensure_ascii=False))
            else:
                print(text)
            return 0
        except Exception as exc:
            print(json.dumps({'ok': False, 'error': f'{type(exc).__name__}: {exc}'}, ensure_ascii=False))
            return 1
    only_command = bool(args) and args[0] == '--command'
    if only_command:
        args = args[1:]
    # --env KEY=VALUE (any number, before the stage): what the app's GUI puts in a worker's environment
    # (RGB_MOCAP_COMPUTE_MODE, RGB_MOCAP_EXMR_OPTIONS, RGB_MOCAP_FLOW_*...)
    while len(args) >= 2 and args[0] == '--env':
        key, sep, value = args[1].partition('=')
        if sep and key.startswith(('RGB_MOCAP_', 'PYTORCH_', 'CUDA_')):
            os.environ[key] = value
        args = args[2:]
    if args and args[0] == '--check':
        try:
            check_install()
            print(json.dumps({'ok': True, 'home': str(HOME)}))
            return 0
        except Exception as exc:
            print(json.dumps({'ok': False, 'error': f'{type(exc).__name__}: {exc}'}, ensure_ascii=False))
            return 1
    if not args:
        print('uso: tlender_run.py [--command] <etapa> [args...]', file=sys.stderr)
        return 2
    # the Mocap tab's Export with Root motion "in place": RGB MoCap's export here, with the travel taken out
    if os.environ.get('RGB_MOCAP_TLENDER_INPLACE') == '1' and args[0] in ('save_fbx', 'copy_bvh'):
        try:
            check_install()
            sys.path.insert(0, str(HOME / '_tlender'))
            from tlender_inplace import run as run_in_place
            return run_in_place(HOME, args[0], args[1:])
        except Exception as exc:
            print('@@MOCAP@@' + json.dumps({'type': 'failed', 'message': f'{type(exc).__name__}: {exc}'},
                                           ensure_ascii=False), flush=True)
            return 1
    try:
        check_install()
        from mocap.paths import worker_command
        cmd = worker_command(args[0], *args[1:])
    except Exception as exc:
        print('@@MOCAP@@' + json.dumps({'type': 'failed', 'message': f'{type(exc).__name__}: {exc}'},
                                       ensure_ascii=False), flush=True)
        return 1
    if only_command:
        print(json.dumps({'argv': cmd}, ensure_ascii=False))
        return 0
    return subprocess.run(cmd, cwd=str(HOME)).returncode


if __name__ == '__main__':
    sys.exit(main())
