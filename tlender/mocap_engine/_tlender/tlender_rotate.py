"""Girar o vídeo na aba Mocap do Tlender: uma cópia girada que o motor recebe no lugar do vídeo original.

O celular às vezes grava de lado ou de cabeça para baixo sem guardar a rotação (ou guarda errado). O Tlender mostra o
vídeo girado na prévia e o motor do RGB MoCap recebe esta cópia (o `prepare` dele relê com o FFmpeg e grava o
`input.mp4` de 30 qps). A rotação que o arquivo já guarda (celular em retrato) o FFmpeg aplica sozinho antes da nossa
(o mesmo que o `prepare` faz), então `--rotate` é a rotação a mais, no sentido horário, sobre o vídeo como ele aparece.

    <home>/runtime/python.exe -I -X utf8 -u -B <home>/_tlender/tlender_rotate.py --input V --rotate 90|180|270 --output C

- Os pixels são girados (não só a marca de rotação do contêiner): todo leitor do motor (FFmpeg, OpenCV, decord) vê o
  vídeo de pé, sem depender de quem respeita a marca.
- Sem perda visível: H.264 CRF 14 (o `prepare` dele usa CRF 18), os mesmos quadros e tempos (`-fps_mode passthrough`),
  sem áudio (o motor não usa).
- A cópia vai para um `.partial.mp4` e só troca de nome no fim (cancelar não deixa um arquivo pela metade); a data dela
  fica a do original, então refazer a cópia dá o mesmo projeto no RGB MoCap (`project_key` usa caminho, tamanho e data).
- Já existindo, é reaproveitada (`complete` com `cached`).
Saída: as linhas `@@MOCAP@@` do worker dele (`progress` com os quadros, `complete` com `output`, ou `failed`).
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

HOME = Path(__file__).resolve().parents[1]
FILTERS = {90: 'transpose=clock', 180: 'hflip,vflip', 270: 'transpose=cclock'}


def emit(kind: str, **fields) -> None:
    print('@@MOCAP@@' + json.dumps({'type': kind, **fields}, ensure_ascii=False), flush=True)


def command(ffmpeg: str, source: Path, rotate: int, partial: Path) -> list[str]:
    return [ffmpeg, '-hide_banner', '-loglevel', 'error', '-nostats', '-progress', 'pipe:1', '-i', str(source),
            '-map', '0:v:0', '-an', '-sn', '-dn', '-vf', FILTERS[rotate], '-c:v', 'libx264', '-preset', 'veryfast',
            '-crf', '14', '-pix_fmt', 'yuv420p', '-fps_mode', 'passthrough', '-movflags', '+faststart',
            '-map_metadata', '-1', '-y', str(partial)]


def rotate(source: Path, degrees: int, output: Path) -> bool:
    """True when the copy was made now, False when it already existed."""
    if output.is_file() and output.stat().st_size > 0:
        return False
    from mocap.video import executable, probe
    info = probe(source)
    frames = max(1, int(info.get('frames') or 0))
    output.parent.mkdir(parents=True, exist_ok=True)
    partial = output.with_name(output.stem + '.partial.mp4')
    emit('progress', stage='rotate', current=0, total=frames, message=f'Rotating the video {degrees}°')
    proc = subprocess.Popen(command(executable('ffmpeg'), source, degrees, partial), stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, encoding='utf-8', errors='replace', creationflags=0x08000000)
    for line in proc.stdout:
        key, _, value = line.strip().partition('=')
        if key == 'frame' and value.isdigit():
            emit('progress', stage='rotate', current=min(int(value), frames), total=frames,
                 message=f'Rotating the video {degrees}°')
    error = proc.stderr.read()
    if proc.wait() != 0:
        partial.unlink(missing_ok=True)
        raise RuntimeError('FFmpeg: ' + (error.strip().splitlines() or ['falhou'])[-1])
    os.replace(partial, output)
    stat = source.stat()
    os.utime(output, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    return True


def main() -> int:
    sys.path.insert(0, str(HOME))
    from _tlender.tlender_run import environment
    environment()
    parser = argparse.ArgumentParser()
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--rotate', type=int, choices=sorted(FILTERS), required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        made = rotate(args.input.resolve(), args.rotate, args.output.resolve())
        emit('complete', stage='rotate', cached=not made, output=str(args.output.resolve()))
        return 0
    except Exception as exc:
        emit('failed', stage='rotate', message=f'{type(exc).__name__}: {exc}')
        return 1


if __name__ == '__main__':
    sys.exit(main())
