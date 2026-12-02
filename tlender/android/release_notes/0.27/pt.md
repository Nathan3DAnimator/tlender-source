# Tlender Mobile 0.27
@date 2026-11-22
@summary Denoise temporal na render de animação, drivers liga/desliga iguais ao Blender, cor do fur na vista, Tempo real nítido sem DLSS e ossos com Visível e Selecionável.

Estas são as notas da versão 0.27 do Tlender Mobile, as mesmas do Tlender 0.45 do PC.

## Denoise temporal na render de animação {#tdenoise}
@kind novo
Na render de animação (Ctrl+F12), cada quadro era limpo pelo denoiser sozinho, e o ruído que sobrava piscava de um quadro
para o outro. Com a opção nova Render > Denoise temporal na animação (ligada por padrão), cada quadro continua o denoise do
anterior, levado pelo movimento dos objetos, dos personagens e da câmera. No Tempo real os históricos do motor seguem de um
quadro para o outro; no Ray Tracing e no Render X a imagem do denoiser (Open Image Denoise ou DLSS) é estabilizada pelo
passe Vector. O que muda de verdade (uma sombra que andou, uma luz que acendeu) não fica para trás, e um corte de câmera
começa de novo. Nos testes, o piscar nos pixels parados caiu para menos da metade, sem rastro no que se move. No celular vale para o Tempo real (o Open Image Denoise não existe no Android).

## Drivers liga/desliga iguais ao Blender {#drivers}
@kind correcao
Rigs com ossos que funcionam como interruptores (mover o osso até o limite liga ou desliga olhos, acessórios, IK/FK) não
mudavam no limite em alguns personagens. Um driver que escreve num liga/desliga agora só liga perto de 1 e os números
inteiros são cortados, como no Blender; a curva do driver pega o valor da chave só bem perto dela; o interruptor
"enabled" das restrições, os drivers de entradas de grupos de nodes (o brilho da íris) e a visibilidade das coleções de
ossos passaram a ser importados. Conferido nos rigs FNAF 2 da NovaBandit contra o Blender 5.3.

## Fur com a cor do material na vista {#fur}
@kind melhoria
O fur com material próprio só mostrava a cor no render: na vista aparecia cinza quando a cor vinha de uma textura. Agora
cada fio pega a cor do material na raiz, com a textura pelo UV da superfície, no Material Preview e no Sólido > Textura;
no Sólido > Material fica a cor do material, como na malha.

## Tempo real nítido sem DLSS {#nitido}
@kind melhoria
Sem DLSS, a resolução Automática do Tempo real caía até a metade em cenas pesadas e a vista ficava borrada (o TSR não
recupera o detalhe de uma imagem menor). Com a vista parada, a resolução volta à cheia; mexendo, ela desce de novo para
manter a fluidez.

## Ossos com Visível e Selecionável {#ossos}
@kind novo
O painel do osso ganhou Visível e Selecionável, e o Outliner mostra em cada osso o olho e a seta (Shift no olho: os ossos
de baixo também). Um osso não selecionável continua à vista, mas cliques, caixas e Selecionar tudo passam por ele. Os dois
vêm e vão no .blend, como no Blender.
