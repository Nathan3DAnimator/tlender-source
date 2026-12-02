# Tlender 0.13
@date 2026-10-30
@summary Kernels da GPU até 6× mais rápidos para compilar, abrir um arquivo e apertar F12 em segundos, o editor de vídeo como o do Blender e Recalcular normais para dentro.

Estas são as notas da versão 0.13: a compilação dos kernels da GPU refeita para quem só quer abrir e renderizar, o
editor de vídeo e a sugestão 15 enviada pelo programa.

## Kernels da GPU muito mais rápidos {#kernels}
@kind desempenho
O driver da placa de vídeo compilava o kernel inteiro, inclusive as partes que a cena não usa, e o kernel de uma cena
com nodes levava dezenas de segundos (minutos nas variantes maiores). Agora o Tlender corta essas partes antes de
entregar o kernel ao driver, e o interpretador de nodes não é mais copiado em três lugares quando a cena não precisa.
- Ao abrir um arquivo, o kernel daquela cena começa a compilar na hora; quando você aperta F12, ele já está pronto ou
  quase.
- O aquecimento ao abrir o programa compila só os kernels sem nodes (segundos), e pausa enquanto o kernel que você está
  esperando compila.
- Os kernels das cenas que você usa ficam guardados: depois de uma atualização eles são refeitos logo ao abrir.

| Compilar um kernel a frio (RTX 3060) | Antes | Agora |
|---|---|---|
| Material com Principled, imagem, Mapping e Math | 26,4 s | 5,8 s |
| Só um Principled | 12,8 s | 3,8 s |
| Cena sem nodes | 2,8 s | 1,6 s |
| Kernel com todos os nodes | 737 s | 118 s |

| Abrir um .blend e apertar F12 | Antes | Agora |
|---|---|---|
| Primeira amostra, primeira vez (kernels a frio) | 31,5 s | 20 s |
| Primeira amostra, segunda vez | — | 1,9 s |

## Editor de vídeo {#video-editing}
@kind novo
O Sequenciador agora edita vídeo como o Video Sequencer do Blender: filmes (com o som), imagens, sequências de imagens,
cores, textos, camadas de ajuste, transições (Cruzar, Cruzar com gama, Wipe) e efeitos (Somar, Subtrair, Multiplicar,
Alpha Over, Alpha Under, Mistura de cor, Glow, Desfoque gaussiano, Controle de velocidade, Multicâmera).
- Cada strip tem os 26 modos de mistura do Blender, opacidade com keyframes e fades, posição, escala, rotação, origem,
  espelho, corte, saturação e multiplicar.
- A aba Video Editing mostra a Prévia do sequenciador com o quadro da edição.
- Com strips de imagem e Pós-processamento > Sequenciador ligado, F12 mostra o quadro da edição e Ctrl+F12 grava o
  vídeo com o som.
- Os projetos do VSE do Blender são importados do .blend, e o resultado bate com o render do Blender 5.3 (mais de 50 casos
  comparados pixel a pixel).

## Recalcular normais para dentro e o menu Normais {#normals}
@kind melhoria
Malha > Normais fica direto no menu Malha (antes estava escondido em Hard surface) e abre com Alt+N, como no Blender:
Inverter, Recalcular para fora (Shift+N) e Recalcular para dentro (Shift+Ctrl+N, novo).
