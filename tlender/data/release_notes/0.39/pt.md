# Tlender 0.39
@date 2026-11-21
@summary Cenas pesadas de animação 4 vezes mais rápidas no play, sem travadas do autossalvamento e do desfazer; G e R pela câmera e G/S com X e Y no Graph Editor como no Blender; no mocap, pés que não deslizam, dedos certos e pelve sem trancos.

Estas são as notas da versão 0.39: cenas pesadas de animação rápidas e o mocap mais limpo.

## Play rápido em cenas pesadas {#play-rapido}
@kind desempenho
Uma cena com um personagem cheio de modificadores e um mocap gravado quadro a quadro tocava a 8 quadros por segundo e agora
toca a 33. O vídeo de fundo de uma câmera só é lido quando alguma vista está olhando por ela (antes o play esperava o vídeo em
todo quadro); as tarefas divididas entre os núcleos não esperam mais os núcleos que não têm o que fazer; e o Mirror antes do
Armature (um corpo com shape keys de rosto) só atualiza as posições, 12 vezes mais rápido.

## Sem travadas ao trabalhar {#sem-travadas}
@kind desempenho
Salvar uma cena com mais de um milhão de keys levava 3,3 segundos e o autossalvamento travava o programa esse tempo a cada 2
minutos: agora leva 0,45 segundo, o arquivo sai igual, e o autossalvamento espera um segundo em que você não está mexendo. Cada
passo do desfazer copiava todas as keys da cena (de 80 a 400 ms em cada ação e gigabytes de memória numa sessão longa): agora os
passos compartilham as curvas que não mudaram.

## G e R pela câmera {#camera-g-r}
@kind correcao
Olhando pela câmera (Numpad 0) com a câmera selecionada, G move a câmera seguindo o mouse e R gira a câmera em volta do centro
da vista, como no Blender (antes o G quase não andava e o R não girava). G e depois Z Z anda para frente e para trás. As outras
vistas 3D que olham pela câmera acompanham quando ela se move em outra vista ou pela animação.

## X e Y no Graph Editor {#graph-x-y}
@kind melhoria
No Graph Editor, G X move as keys só no tempo e G Y só no valor; S X escala só no tempo e S Y só no valor, como no Blender (a
linha vermelha ou verde mostra o eixo). Durante G, R ou S, o X não apaga mais as keys.

## Pés que não deslizam no mocap {#pes-mocap}
@kind correcao
Quando o mocap de um vídeo anda alguns centímetros acima do chão, o Retarget não achava nenhum pé apoiado e o personagem
escorregava junto (30 a 50 cm a cada passo). Agora o take inteiro é posto no chão dele e o apoio é reconhecido mesmo com o pé do
vídeo escorregando devagar: o pé fica parado no apoio (cerca de 2 cm) e anda inteiro nos passos.

## Dedos certos no Retarget {#dedos-retarget}
@kind correcao
Em rigs em que as falanges somam a rotação de outro osso (uma falange copiando um controle de curvar o dedo, a ponta copiando a
falange do meio), o Retarget gravava as falanges no controle, que gira o dedo inteiro, e a ponta dobrava até 100 graus a mais.
Agora cada falange recebe a sua rotação, descontando o que a restrição soma, e os controles entre a mão e o dedo voltam ao
repouso.

## Pelve sem trancos no mocap {#pelve-mocap}
@kind melhoria
Um quadro (ou até três) em que a pelve do mocap pula para baixo, para cima ou para o lado e volta é corrigido quando o resultado
entra na cena, e o corpo todo acompanha; movimentos rápidos de verdade, como um giro ou um agachamento, não são tocados.

## Crash ao abrir um vídeo no mocap {#crash-video-mocap}
@kind correcao
O programa podia fechar quando a aba Mocap olhava a rotação de um vídeo enquanto a vista mostrava o mesmo vídeo.

## Retarget em personagens de peças rígidas {#retarget-pecas}
@kind melhoria
Personagens feitos de peças presas aos ossos (como os animatrônicos, em que cada peça da malha é filha de um osso e só os fios
têm pesos) agora têm o esqueleto reconhecido pelo Retarget: antes ele via só os fios e não achava nem o quadril. Dos 15
personagens do FNAF 2 da NovaBandit, os 15 são reconhecidos (antes 9).
