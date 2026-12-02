"""O que o gestor de modelos do Tlender mostra além da lista básica do `--info` (plano RG3).

Lê as tabelas do próprio RGB MoCap, como o Model Manager dele (`mocap/model_manager.py`, `mocap/models.py`):
- `workflows`: para cada modelo de movimento (ExMR, FlowHMR, GVHMR, MAMMA, PromptHMR, GEM-X, PEAR) os arquivos que as
  etapas dele usam (`model_manager.workflow_catalog`, a mesma conta da tela dele);
- por arquivo: o texto de `MANUAL_INSTRUCTIONS`, a página de download (`manual_download_page`), o SHA-256 esperado e se
  dá para importar um arquivo baixado à mão (as regras de `import_model_file`).
Nada aqui muda o código do RGB MoCap; uma tabela que falhar (um runtime opcional sem instalar) só fica de fora.
"""
from __future__ import annotations


def importable(models, m) -> bool:
    # import_model_file aceita: os modelos de corpo (SMPL-X, SMPL), o SMPL-H do AMASS, a geometria do PEAR e todo
    # arquivo com SHA-256 fixo
    return m.key in ('smplx', 'smpl', 'smplh', 'pear_geometry') or bool(m.expected_sha256)


def workflows() -> dict:
    try:
        from mocap.model_manager import workflow_catalog, workflow_name
        out = {}
        for key, keys in workflow_catalog().items():
            try:
                label = workflow_name(key)
            except Exception:
                label = key
            out[key] = dict(label=label, models=sorted(keys))
        return out
    except Exception as exc:  # sem a tabela, o Tlender agrupa pelas etapas de cada modelo
        return {'_error': f'{type(exc).__name__}: {exc}'}


def extra(models) -> dict:
    """{key: {instructions, page, sha256, importable}} para cada arquivo de models.MODELS_LIST."""
    out = {}
    for m in models.MODELS_LIST:
        try:
            page = models.manual_download_page(m.key)
        except Exception:
            page = m.url
        out[m.key] = dict(instructions=models.MANUAL_INSTRUCTIONS.get(m.key, ''), page=page or m.url,
                          sha256=m.expected_sha256 or '', importable=importable(models, m))
    return out
