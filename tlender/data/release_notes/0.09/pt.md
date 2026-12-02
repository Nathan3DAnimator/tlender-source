# Tlender 0.09
@date 2026-10-29
@summary Animação de abertura, o Tlender abre quase o dobro de rápido, o crash do compositor com Motion Tracking corrigido e o progresso do Tudo automático.

Estas são as notas da versão 0.09. Cada item diz o que mudou e, nas otimizações, os números de antes e de agora.

## Animação de abertura {#intro}
@kind novo
Enquanto o programa carrega, o símbolo do Tlender se forma na tela, sem fundo, contando o que o programa faz:
partículas voam e viram os vértices (simulação), as arestas se ligam num aramado que gira para a frente (modelagem),
argila sobe pelo T e um pincel pinta as cores (texturização), e o anel é desenhado pelo caminho com keyframes e uma
linha do tempo (animação), soltando faíscas. Depois um brilho e o programa aparece.
- Um clique pula a animação.
- Preferências > Interface > Animação de abertura liga e desliga.
![As fases da animação de abertura](abertura.png)

## O Tlender abre mais rápido {#startup}
@kind desempenho
O tempo até a primeira tela caiu quase pela metade. O DLSS passou a iniciar em segundo plano (até ficar pronto, o
denoiser da viewport é o OIDN), os ícones são desenhados em paralelo, as pipelines da viewport ficam num cache em
disco, o dispositivo de GPU da fumaça só é criado quando uma simulação de fumaça roda, e as tabelas do render são
montadas enquanto a placa de vídeo inicia. A janela principal só aparece com o primeiro quadro pronto.

| Etapa | Antes | Agora |
|---|---|---|
| Até a primeira tela | 4,3 s | 2,5 s |
| Ícones | 202 ms | 27 ms |
| Vista de volumes e fumaça | 190 ms | 1,5 ms |
| Primeiro quadro | 290 ms | 60 ms |

## Crash do compositor com Motion Tracking {#compositor-crash}
@kind correcao
Depois do Tudo automático do Motion Tracking, rolar a linha do tempo podia fechar o programa: o compositor ainda lia
os quadros do clipe numa thread enquanto a linha do tempo os trocava. Agora a troca só cancela a composição em curso,
que começa de novo com os quadros novos.

## Tudo automático com progresso {#tracking-progress}
@kind melhoria
O Tudo automático do Motion Tracking mostra a barra de progresso andando o tempo todo, com a etapa em que está
("2 de 5: resolvendo a câmera e a lente"), e a janela não congela mais durante a solução da câmera. Esc cancela.

## Manual dos nodes de simulação {#sim-manual}
@kind melhoria
A referência de nodes do manual ganhou a família Simulação: os 24 nodes da aba Simulation, cada um com a explicação de
todas as entradas e um exemplo. F1 sobre um node no editor abre a página dele.

## Arquivos de áudio Ogg danificados {#ogg}
@kind correcao
Um arquivo Ogg danificado podia levar de 5 a 10 segundos para ser recusado pelo decodificador do Windows. O Tlender
agora confere as páginas do arquivo antes: usa só a parte boa e recusa na hora um arquivo sem nenhuma.

## Volumes VDB espalhados {#vdb}
@kind correcao
Uma grade VDB com partes muito longe umas das outras (um pedaço solto distante, por exemplo) ficava de fora do render.
Agora ela renderiza normalmente, na CPU e na GPU.
