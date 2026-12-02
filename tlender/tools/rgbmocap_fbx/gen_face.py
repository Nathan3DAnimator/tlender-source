"""Grava o rosto do projeto (só leitura) nos dois formatos do RGB MoCap (face_export.write_sidecar), numa pasta minha."""
import sys
from pathlib import Path

root, project, out = sys.argv[1:4]
sys.path.insert(0, root)
from mocap.face_data import FaceArchive, manifest, root_for  # noqa: E402
from mocap.face_export import write_sidecar  # noqa: E402

project = Path(project)
state = manifest(project)
archive = FaceArchive(root_for(project, state))
Path(out).mkdir(parents=True, exist_ok=True)
for ext in ('.txt', '.csv'):
    dest = Path(out) / ('face' + ext)
    if dest.exists():
        dest.unlink()
    print(write_sidecar(dest, archive, project, state, 1, True, 'Pessoa 1'))
