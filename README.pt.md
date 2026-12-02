# Tlender

[English](README.md) · **Português**

**O Tlender é um programa 3D para modelar, animar e renderizar personagens e cenas**, escrito do zero em C11 e Vulkan
para ser rápido. Ele é inspirado no Blender: usa os mesmos atalhos, menus e conceitos, e abre e salva arquivos
`.blend`. O Tlender é um projeto independente, sem vínculo com a Blender Foundation nem aprovação dela.

Este repositório tem o **código-fonte**. O programa pronto fica na
[página de releases](https://github.com/NathanLourencoPeixoto/tlender-releases/releases/latest) (Windows) e no
[Tlender Mobile](https://github.com/NathanLourencoPeixoto/tlender-mobile-releases) (Android).

## Compilar no Windows

Precisa de:
- **Visual Studio 2022** com "Desenvolvimento para desktop com C++" (traz o CMake e o Ninja);
- o **Vulkan SDK** 1.4 (LunarG), com `VULKAN_SDK` definido (o instalador já define);
- opcional: o [sccache](https://github.com/mozilla/sccache) no `PATH` para recompilar mais rápido (ou passe `-NoCache`).

```powershell
powershell -ExecutionPolicy Bypass -File tlender/tools/build.ps1
```

O programa e os testes saem em `tlender/build-dev/Release` (`tlender.exe`, `tlender_tests.exe`).

### Partes opcionais (baixadas de quem as publica, não ficam aqui)

| Script | O que acrescenta | Sem ele |
|---|---|---|
| `tlender/tools/fetch_dlss.ps1` | NVIDIA DLSS (o SDK NGX e as DLLs) | o DLSS aparece como indisponível |
| `tlender/tools/fetch_sam2.ps1` | SAM 2.1 da rotoscopia (ONNX Runtime + DirectML) | sem rotoscopia por IA |
| `tlender/tools/fetch_mocap_models.ps1` | os modelos que os testes do mocap por vídeo usam | o app baixa no primeiro uso |
| `tlender/tools/fetch_arcore.ps1` | Google ARCore para a câmera virtual do Tlender Mobile | a câmera do celular só gira |

Rode o script e compile de novo. O motor de mocap por vídeo (`tlender/mocap_engine`) é instalado de dentro do app.

### Testes

`tlender_tests.exe` (de dentro de `tlender/build-dev/Release`) roda a suíte inteira (dezenas de milhares de
verificações, demora); `tlender_tests.exe <modo>` roda uma área (os modos estão em `tlender/tests/test_core.c`).

### Tlender Mobile (Android)

`tlender/android/build_apk.ps1` monta o APK sem Gradle (precisa do Android SDK e do NDK, `ANDROID_HOME`). Ele assina o
APK com uma chave que cria em `%USERPROFILE%\.tlender-release` na primeira vez.

## Serviços online

Uma build feita a partir deste código não fala com nenhum servidor por padrão: relatórios de bug, de crash, sugestões
e a contagem anônima de uso ficam desligados (`tlender/data/branding/endpoints.ini` sem relay). A procura de
atualização continua lendo as releases oficiais. Se for publicar a sua build, aponte o `endpoints.ini` para os seus
serviços.

## Licença

O Tlender é software livre sob a **GNU General Public License v3 ou posterior** (`LICENSE`), com uma permissão a mais
para usar o NVIDIA DLSS SDK, o Microsoft DirectML e o Google ARCore (`LICENSE-EXCEPTION.md`).

Os componentes de terceiros mantêm as próprias licenças: veja `THIRD_PARTY.md`. **Partes do motor de mocap por vídeo
(`tlender/mocap_engine/third_party`) só podem ser usadas para pesquisa, sem fins comerciais.**

"Blender" é uma marca registrada da Blender Foundation.
