# Motor de mocap do Tlender (código do RGB MoCap)

Esta pasta é uma cópia sem mudanças do RGB MoCap (MIT, origem e commit em `SOURCES_TLENDER.json`). O que é do Tlender
fica só aqui em `_tlender/`:

- `tlender_home.py`: monta a pasta do motor (a "home") juntando este código com os runtimes, modelos e pesos de uma
  instalação do RGB MoCap (junções e hardlinks; a instalação de origem não é alterada).
- No pacote o código vai num `engine.zip` nesta pasta (`make_dist.ps1`); `tlender_home.py` lê de lá ou da pasta solta.
- `tlender_run.py`: roda uma etapa (`worker_boot.py <etapa>`) com o mesmo ambiente do app do RGB MoCap.
- `tlender_catalog.py`: o que o gestor de modelos (Preferências > IA > Mocap) mostra além do `--info`: os arquivos de
  cada modelo de movimento, as instruções de cadastro, a página de download e o SHA-256 (tabelas do próprio RGB MoCap).
- `tlender_view.py`: a aba Mocap (RG4): exporta os pontos 2D que o RGB MoCap já calculou (`exmr_keypoints.pt`) e a
  câmera da "Camera Preview" dele (`mocap.camera_tracks.load`) para arquivos que o Tlender lê sem Python.
- `tlender_install.ps1`: "Instalar motor": copia este código (sem `_tlender/`) para uma pasta nova e roda lá o
  instalador do RGB MoCap sem mudanças (`tools/git_bootstrap.ps1`).
- `tlender_people.py`: várias pessoas na aba Mocap: edita o `people.json` (marcar, nome, cor) pelo código dele, grava as
  opções do modelo e o chão comum no grupo e calcula onde cada take fica na cena comum (`scene_export.context`).
- `tlender_rotate.py`: girar o vídeo na aba Mocap: a cópia girada (pixels girados, H.264 CRF 14, os mesmos quadros) que
  o motor recebe, com o FFmpeg da instalação (`mocap.video.executable`), em `<home>/cache/rotated/`.

Para atualizar o código: copie de novo os arquivos versionados de um commit novo do RGB MoCap (os mesmos excluídos em
`SOURCES_TLENDER.json`), atualize o commit e confira que os runtimes da instalação são do mesmo commit (o
`tlender_run.py --check` compara os hashes do instalador). Plano: `notas-dev/mocap-rgbmocap-embutido-plano.md`.
