"""Monta a pasta do motor de mocap do Tlender (plano RG1).

A pasta do motor ("home") junta duas coisas:
- o código do RGB MoCap que vem dentro do Tlender (`<exe>/mocap_engine`, cópia sem mudanças do commit em
  `SOURCES_TLENDER.json`), copiado arquivo a arquivo;
- o que uma instalação do RGB MoCap tem e o git não guarda (runtimes Python, `models/`, pesos dentro de `third_party/`,
  `tools/bin`, `.setup/`): ligado por junção (pastas) ou hardlink (arquivos), sem copiar gigabytes nem mexer na
  instalação de origem.

Projetos e caches do Tlender ficam na home (pastas de verdade). Rodar com o Python da instalação de origem:
    <origem>/runtime/python.exe -I tlender_home.py --code <mocap_engine> --source <RGB MoCap> --home <pasta>
Saída: uma linha JSON (`ok`, `home`, `copied`, `linked`, `removed`, `error`).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
from pathlib import Path

SKIP_SOURCE = {'.git', '__pycache__', 'projects', 'cache', 'character_scenes', '.venv', 'worker_jobs'}
SKIP_CODE = {'__pycache__', '.git'}
OWN_DIRS = ('projects', 'cache')
MANIFEST = '.tlender_code.json'
STAMP = '.tlender_home.json'


ZIP = 'engine.zip'  # the package's form: RGB MoCap's code in one file (make_dist.ps1), _tlender/ beside it


class Entry:
    """One code file: from the folder, or inside engine.zip."""

    def __init__(self, size: int, mtime: int, path: Path | None = None, zf=None, info=None):
        self.size, self.mtime, self.path, self.zf, self.info = size, mtime, path, zf, info

    def copy_to(self, dst: Path) -> None:
        if self.path is not None:
            shutil.copy2(self.path, dst)
            return
        with self.zf.open(self.info) as src, open(dst, 'wb') as out:
            shutil.copyfileobj(src, out, 1 << 20)
        os.utime(dst, (self.mtime, self.mtime))


_ZIPS = []


def code_files(code: Path) -> dict[str, Entry]:
    out = {}
    for dirpath, dirnames, filenames in os.walk(code):
        dirnames[:] = [d for d in dirnames if d not in SKIP_CODE]
        for name in filenames:
            p = Path(dirpath) / name
            rel = p.relative_to(code).as_posix()
            if rel == ZIP:
                continue
            st = p.stat()
            out[rel] = Entry(st.st_size, int(st.st_mtime), path=p)
    z = code / ZIP
    if z.is_file():
        import time
        import zipfile
        zf = zipfile.ZipFile(z)
        _ZIPS.append(zf)
        for info in zf.infolist():
            if info.is_dir():
                continue
            rel = info.filename.replace('\\', '/')
            if rel in out or any(part in SKIP_CODE for part in rel.split('/')):
                continue
            mtime = int(time.mktime(info.date_time + (0, 0, -1)))
            out[rel] = Entry(info.file_size, mtime, zf=zf, info=info)
    return out


def same_file(a: Entry, b: Path) -> bool:
    try:
        sb = b.stat()
    except OSError:
        return False
    return a.size == sb.st_size and a.mtime == int(sb.st_mtime)


def is_link(p: Path) -> bool:
    try:
        return p.is_symlink() or p.is_junction()  # is_junction: Python 3.12
    except AttributeError:
        try:
            import stat
            st = os.lstat(p)
            return bool(getattr(st, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)
        except OSError:
            return False


def make_junction(target: Path, link: Path) -> None:
    import _winapi
    _winapi.CreateJunction(str(target), str(link))


def link_file(target: Path, link: Path) -> None:
    try:
        os.link(target, link)
    except OSError:
        shutil.copy2(target, link)


def sync_code(code: Path, home: Path, report: dict) -> set[str]:
    files = code_files(code)
    old = set()
    try:
        old = set(json.loads((home / MANIFEST).read_text(encoding='utf-8')).get('files', []))
    except (OSError, ValueError):
        pass
    for rel, src in files.items():
        dst = home / rel
        if dst.exists() and not is_link(dst) and same_file(src, dst):
            continue
        if is_link(dst.parent) or any(is_link(home / Path(rel).parents[i]) for i in range(len(Path(rel).parents) - 1)):
            raise RuntimeError('código caiu dentro de uma pasta ligada: ' + rel)
        dst.parent.mkdir(parents=True, exist_ok=True)
        if dst.exists() or is_link(dst):
            dst.unlink()
        src.copy_to(dst)
        report['copied'] += 1
    for rel in sorted(old - set(files)):
        p = home / rel
        if p.is_file() and not is_link(p):
            p.unlink()
            report['removed'] += 1
    (home / MANIFEST).write_text(json.dumps({'files': sorted(files)}, ensure_ascii=False), encoding='utf-8')
    return set(files)


def link_installed(source: Path, home: Path, code: set[str], report: dict) -> None:
    code_dirs = {''}
    for rel in code:
        parts = rel.split('/')[:-1]
        for i in range(1, len(parts) + 1):
            code_dirs.add('/'.join(parts[:i]))

    def walk(rel_dir: str) -> None:
        src_dir = source / rel_dir if rel_dir else source
        try:
            entries = list(os.scandir(src_dir))
        except OSError:
            return
        for e in entries:
            if e.name in SKIP_SOURCE:
                continue
            rel = f'{rel_dir}/{e.name}' if rel_dir else e.name
            if rel_dir == '' and e.name in OWN_DIRS:
                continue
            dst = home / rel
            if e.is_dir(follow_symlinks=True):
                if rel in code_dirs:
                    walk(rel)
                    continue
                if is_link(dst):
                    continue
                if dst.exists():
                    continue  # pasta de verdade na home (não apagamos nada do usuário)
                dst.parent.mkdir(parents=True, exist_ok=True)
                make_junction(Path(e.path), dst)
                report['linked'] += 1
            else:
                if rel in code or dst.exists():
                    continue
                dst.parent.mkdir(parents=True, exist_ok=True)
                link_file(Path(e.path), dst)
                report['linked'] += 1

    walk('')


def code_hash(code: Path) -> str:
    h = hashlib.sha256()
    for rel, e in sorted(code_files(code).items()):
        h.update(f'{rel}\0{e.size}\0{e.mtime}\n'.encode('utf-8'))
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--code', required=True)
    ap.add_argument('--source', required=True)
    ap.add_argument('--home', required=True)
    ap.add_argument('--check', action='store_true', help='só diz se a home está em dia')
    a = ap.parse_args()
    code, source, home = Path(a.code).resolve(), Path(a.source).resolve(), Path(a.home).resolve()
    report = {'ok': False, 'home': str(home), 'copied': 0, 'linked': 0, 'removed': 0}
    try:
        if not (source / 'runtime' / 'python.exe').is_file() or not (source / 'worker_boot.py').is_file():
            raise RuntimeError('não é uma instalação do RGB MoCap: ' + str(source))
        if home == source or source in home.parents:
            raise RuntimeError('a pasta do motor não pode ficar dentro da instalação de origem')
        digest = code_hash(code)
        try:
            stamp = json.loads((home / STAMP).read_text(encoding='utf-8'))
        except (OSError, ValueError):
            stamp = {}
        up_to_date = stamp.get('code') == digest and stamp.get('source') == str(source)
        if a.check:
            report.update(ok=True, up_to_date=up_to_date)
            print(json.dumps(report, ensure_ascii=False))
            return 0
        home.mkdir(parents=True, exist_ok=True)
        for d in OWN_DIRS:
            (home / d).mkdir(exist_ok=True)
        files = sync_code(code, home, report)
        link_installed(source, home, files, report)
        (home / STAMP).write_text(json.dumps({'code': digest, 'source': str(source)}), encoding='utf-8')
        report['ok'] = True
    except Exception as exc:  # o Tlender mostra a mensagem
        report['error'] = f'{type(exc).__name__}: {exc}'
    print(json.dumps(report, ensure_ascii=False))
    return 0 if report['ok'] else 1


if __name__ == '__main__':
    sys.exit(main())
