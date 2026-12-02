"""Várias pessoas na aba Mocap do Tlender (plano RG4, "Achar pessoas").

O que a janela do RGB MoCap faz no próprio processo (PySide6) e o Tlender não pode fazer em C sem perder a precisão do
`people.json` (o `input` guarda o mtime em nanossegundos, maior que 2^53): marcar, renomear e mudar a cor de uma pessoa
(`people_ui.py`: `save_people`), gravar as opções do modelo no projeto das pessoas antes de reconstruir (`gui.py:
run_full`) e o chão comum (`scene_floor.save_config`), e a posição de cada take na cena comum (`scene_camera.py` +
`scene_export.context`, a mesma conta da exportação dele). Rodado com o Python comum da home:
    <home>/runtime/python.exe -I -X utf8 -u -B <home>/_tlender/tlender_people.py <comando> ...
Comandos:
    edit <raiz> <json>     {"people": [{"id": 1, "name": "...", "checked": true, "color": "#rrggbb"}], "active": 1}
    options <raiz> <json>  {"exmr_options": {...}, "flow_options": {...} (somado ao que já existe), "floor": {...}}
    scene <raiz> <tipo>    prepara as câmeras da cena e grava <raiz>/tlender_people_scene.json com a matriz de cada take
Saída: as linhas `@@MOCAP@@` do worker dele (`complete` com `output`, ou `failed`).
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

HOME = Path(__file__).resolve().parents[1]


def emit(kind: str, **fields) -> None:
    print('@@MOCAP@@' + json.dumps({'type': kind, **fields}, ensure_ascii=False), flush=True)


def edit(root: Path, patch: dict) -> Path:
    from mocap.people_store import load_people, save_people
    state = load_people(root)
    if state is None:
        raise ValueError('people.json não existe: rode Achar pessoas')
    by_id = {p['id']: p for p in state['people']}
    for change in patch.get('people', []):
        person = by_id.get(int(change['id']))
        if person is None:
            raise ValueError(f"a pessoa {change['id']} não existe mais")
        if 'name' in change:
            name = str(change['name']).strip()
            if not name or len(name) > 120:
                raise ValueError('nome inválido')
            person['name'] = name
        if 'checked' in change:
            person['checked'] = bool(change['checked'])
        if 'color' in change:
            color = str(change['color'])
            if len(color) != 7 or color[0] != '#':
                raise ValueError('cor inválida')
            int(color[1:], 16)
            person['color'] = color.lower()
    if 'active' in patch and int(patch['active']) in by_id:
        state['active'] = int(patch['active'])
    save_people(root, state)
    return root / 'people.json'


def options(root: Path, values: dict) -> Path:
    from mocap.storage import atomic_json
    path = root / 'project.json'
    state = json.loads(path.read_text(encoding='utf-8'))
    if 'exmr_options' in values:  # gui.py run_full: substitui
        state['exmr_options'] = values['exmr_options']
    if 'flow_options' in values:  # gui.py run_full: {**antigo, **novo}
        state['flow_options'] = {**state.get('flow_options', {}), **values['flow_options']}
    atomic_json(path, state)
    if 'floor' in values:  # gui.py save_correction_options com pessoas
        from mocap.scene_floor import save_config
        save_config(root, values['floor'])
    if 'correction' in values:  # Aplicar correção: os mesmos ajustes em todo take (o prepare_person grava em cada um)
        from mocap.correction_settings import correction_options
        from mocap.people_store import load_people, safe_child
        chosen = correction_options(values['correction'])
        for person in (load_people(root) or {}).get('people', []):
            for take in person.get('takes', []):
                take_path = safe_child(root, take['project']) / 'project.json'
                if take_path.is_file():
                    state = json.loads(take_path.read_text(encoding='utf-8'))
                    state['correction'] = chosen
                    atomic_json(take_path, state)
    return path


def scene(root: Path, kind: str) -> Path:
    from mocap.people_store import load_people, safe_child
    from mocap.storage import atomic_json
    state = load_people(root)
    if state is None:
        raise ValueError('people.json não existe: rode Achar pessoas')
    takes = []
    for person in state['people']:
        for take in person.get('takes', []):
            project = safe_child(root, take['project'])
            if (project / f'{kind}_mixamo.json').is_file():
                takes.append((person, take, project))
    error_all = None
    if takes:
        # scene_boot.py <raiz>, como a janela dele faz ao abrir a cena das pessoas (scene_data.prepare_camera_process)
        try:
            from mocap.scene_camera import prepare_cameras
            prepare_cameras(root)
            from mocap.scene_floor import read_config, resolve
            if read_config(root) is not None:
                try:
                    resolve(root)
                except FileNotFoundError:
                    pass
        except Exception as exc:  # sem a cena comum cada take fica onde o modelo pôs
            error_all = f'{type(exc).__name__}: {exc}'
    rows = []
    for person, take, project in takes:
        row = dict(person=person['id'], name=person['name'], color=person['color'], project=str(project),
                   first=take['first'], end=take['end'], transform=None, error=error_all)
        if error_all is None:
            try:
                from mocap.scene_export import context
                row['transform'] = context(root, project)['transform']
            except Exception as exc:
                row['error'] = f'{type(exc).__name__}: {exc}'
        rows.append(row)
    out = root / 'tlender_people_scene.json'
    atomic_json(out, dict(version=1, kind=kind, takes=rows))
    return out


def main() -> int:
    sys.path.insert(0, str(HOME))
    from _tlender.tlender_run import environment
    environment()
    args = sys.argv[1:]
    try:
        if len(args) != 3 or args[0] not in ('edit', 'options', 'scene'):
            raise ValueError('uso: tlender_people.py edit|options|scene <raiz> <json|tipo>')
        root = Path(args[1]).resolve()
        if args[0] == 'edit':
            output = edit(root, json.loads(args[2]))
        elif args[0] == 'options':
            output = options(root, json.loads(args[2]))
        else:
            from mocap.runtime_limits import configure_preview_cpu
            configure_preview_cpu()
            output = scene(root, args[2])
        emit('complete', stage='people_' + args[0], output=str(output))
        return 0
    except Exception as exc:
        emit('failed', stage='people_' + (args[0] if args else ''), message=f'{type(exc).__name__}: {exc}')
        return 1


if __name__ == '__main__':
    sys.exit(main())
