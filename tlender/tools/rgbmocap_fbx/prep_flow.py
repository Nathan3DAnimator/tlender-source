"""Roda flow_export.prepare numa CÓPIA do projeto FlowHMR (a pasta do usuário não é tocada)."""
import sys
from pathlib import Path

root = Path(sys.argv[1])
copy = Path(sys.argv[2])
kind = sys.argv[3] if len(sys.argv) > 3 else 'corrected_initial'
sys.path.insert(0, str(root / 'runtime_flow'))
sys.path.insert(0, str(root))
sys.path.insert(0, str(root / 'third_party' / 'FlowHMR'))
import mocap.motion_tools as mt  # noqa: E402
import mocap.result_artifacts as ra  # noqa: E402

mt.result_is_current = lambda *a, **k: True
ra.begin_update = lambda *a, **k: None
ra.commit_artifacts = lambda *a, **k: None
import mocap.flow_export as fe  # noqa: E402

fe.prepare(copy, emit=lambda *a, **k: None, kind=kind)
print('ok')
