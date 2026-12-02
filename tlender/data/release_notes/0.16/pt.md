# Tlender 0.16
@date 2026-11-03
@summary Os relatórios de 02/11: crashes corrigidos, seleção pela malha pelo controle da rig, quadro do rosto de qualquer rig, multidões que desviam de objetos animados e links do Blender.

Estas são as notas da versão 0.16, feita a partir dos relatórios e sugestões que vocês mandaram em 02/11. Obrigado a
todos que enviaram!

## Seleção pela malha pelo controle da rig {#mesh-pick-controls}
@kind melhoria
O relatório "Botão mesh picking": clicar na malha selecionava o osso ligado direto a ela, não o controle que o anima.
- Sem um controle escolhido pelo rigger, o Tlender acha o controle na própria rig: o IK ativo leva ao controle do IK, o
  switch IK/FK escolhe a cadeia que está valendo, as restrições e os pais levam do osso de deformação ao controle, e
  ossos auxiliares ocultos sobem até o controle visível (nunca até o root).
- Mudar o switch IK/FK muda o que o clique seleciona. Em Propriedades > Armature > Seleção pela malha, cada osso mostra
  "Automático (controle de agora)".
- Testado numa rig do Auto-Rig Pro: braço, mão, cabeça, dedos, coluna e pé levam aos controles certos.

## Quadro do rosto de qualquer rig {#face-board}
@kind novo
O relatório "Problemas no facial rig": o editor Controles faciais só funcionava com rigs geradas no Tlender.
- Com qualquer armature ativa, Detectar do rig põe no quadro os controles visíveis sob a cabeça, no lugar em que estão
  no rosto visto de frente; Adicionar selecionados põe os ossos selecionados no Modo Pose.
- Editar: clique seleciona (Shift soma), arraste move e Remover tira do quadro. O quadro fica salvo no arquivo.

## Multidões e objetos animados {#crowd-moving}
@kind melhoria
O relatório "Crowd não reage a animações": os agentes atravessavam objetos que se movem no cenário.
- Malhas animadas (com action, ou filhas de algo animado) viram obstáculos que se movem: os agentes preveem o caminho
  delas, desviam, diminuem o passo ou esperam na beira até o objeto passar, e seguem depois.
- Vale mesmo sem os nodes Desviar e Paredes; o objeto não fica mais preso como uma parede parada onde estava no início.

## Links do Blender {#blend-links}
@kind novo
O relatório e a sugestão sobre cenas montadas com assets linkados: a casa vinha sem os móveis.
- As coleções linkadas de outros .blend agora vêm das bibliotecas e aparecem no lugar de cada instância.
- Se a biblioteca mudou de lugar, o Tlender a procura pelo nome na pasta do arquivo e na de cima. Na importação, a nova
  Pasta das bibliotecas (como o Find Missing Files do Blender) diz onde mais procurar, nas subpastas também.
- O que não for achado aparece no relatório da importação com o nome do arquivo.

## Atribuir material a partes do objeto {#material-assign}
@kind novo
O relatório "Não há botão de assinalar material": no Modo Edição, embaixo dos slots de material, Atribuir (as faces
selecionadas usam o slot ativo), Selecionar e Desmarcar (as faces do slot), como no Blender.

## Correções {#fixes}
@kind correcao
- O programa fechava ao mostrar a aba Modificadores de um objeto com um modificador recolhido (e as restrições
  recolhidas também).
- O programa podia fechar ao sair depois de usar as prévias dos nodes no Shader Editor (heap corrompido).
- Os relatórios de crash de todos os usuários agora vão aos desenvolvedores sem perguntar (só o texto e o minidump, nunca
  a cena); dá para desligar em Preferências.
- O Seletor de personagem não desenha mais a rig por cima dos botões e da Biblioteca de poses.
