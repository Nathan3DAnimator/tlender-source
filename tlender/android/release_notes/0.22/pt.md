# Tlender Mobile 0.22
@date 2026-11-21
@summary Rigs de animatrônicos e de outros programas iguais ao Blender: pistões, fios que arrastam no play, olhos com driver; o Retarget reconhece muito mais personagens (Valorant, FNAF, Poppy, Mario, Woody); 5 arquivos que fechavam o programa agora abrem; câmeras e luzes de área fáceis de selecionar.

Estas são as notas da versão 0.22 do Tlender Mobile: rigs de terceiros funcionando como no Blender.

## Rigs de animatrônicos iguais ao Blender {#rigs-blender}
@kind correcao
Dos 15 personagens do FNAF 2 da NovaBandit, 14 agora se movem exatamente como no Blender, em qualquer pose (antes 4). As peças
presas aos pistões (que usam IK um para o outro) ficavam até 2,5 m fora do lugar; os fios em que cada osso aponta para o
próximo entortavam até 0,7 m; o segundo modificador Armature de uma malha era ignorado quando o primeiro estava vazio; os olhos
mudavam de tamanho errado porque a curva do driver usava uma regra antiga das alças Bezier (agora a do Blender atual, em toda
curva de animação); e um driver que aponta para um osso que não existe agora roda uma vez e depois deixa o valor, como no
Blender. Na Puppet, as duas IK do mesmo braço são resolvidas uma depois da outra, como no Blender (de 88 cm para 2 cm).

## Fios que arrastam no play {#fios-play}
@kind melhoria
Nos rigs com "física" de fios (cada osso do fio apontando para o próximo, ligado pela chave WirePhysics), o fio fica para trás
da mão enquanto a animação toca, como no Blender; parado, ou rolando a timeline, ele fica no lugar em que assenta.

## Retarget reconhece mais personagens {#retarget-personagens}
@kind melhoria
O esqueleto é reconhecido em muito mais rigs: os agentes do Valorant (ossos importados sem o tamanho certo), os FNAF 1 em que
o "Shoulder" é o braço, os humanos do FNAF 2, Mario, Woody (de pé com o Y para cima), Kissy Missy e Withered Huggy (pernas em
muitos pedaços), BoxyBoo, Pianosaurus, Roxanne, Mimic, Plushtrap e os animatrônicos com coxas de outro nome ou o quadril ao lado
da coluna. Fios e cabos não são mais confundidos com pernas ou dedos, e os bichos que andam de quatro (CatNap, Yarnaby) têm as
patas da frente como patas. Num levantamento de 254 rigs, 56 ficaram melhores.

## Arquivos que fechavam o programa {#crashes-abrir}
@kind correcao
Cinco rigs fechavam o Tlender ao abrir (propriedades personalizadas em listas de grupos e actions de bibliotecas lidas antes dos
objetos), e o rig do Einar travava a abertura (um Surface Deform cujo alvo também tem Surface Deform): agora todos abrem.

## Câmeras e luzes fáceis de selecionar {#selecionar-luzes}
@kind correcao
Uma luz de área só era selecionada perto do centro, mesmo com o quadrado (ou disco) desenhado bem maior, e a câmera por um
quadro fixo, que não era o que aparece. Agora o clique vale nas mesmas linhas que você vê: o quadrado ou disco da luz de área e o
seu interior, o cone do spot, a linha do sol e o quadro da câmera pela lente, sensor e tamanho de exibição.
