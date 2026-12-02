# Tlender Mobile 0.26
@date 2026-11-22
@summary Mover e girar ossos com Child Of sem pular, correntes de ossos da simulação que não giram mais sozinhas e o fim de um fechamento do programa no editor de drivers.

Estas são as notas da versão 0.26 do Tlender Mobile: os relatórios de bug #177, #178 e #179, as mesmas do Tlender 0.44 do PC.

## G e R em ossos com restrições {#childof}
@kind correcao
Mover (G) ou girar (R) um osso com Child Of em Modo Pose, como a cabeça de um rig com troca de espaço, fazia o osso pular
para longe do mouse quando o alvo do Child Of já tinha sido movido: as restrições eram somadas duas vezes. Agora o osso fica
embaixo do mouse, como no Blender (relatório #178).

## Correntes da simulação de ossos assentam {#bonesim}
@kind correcao
Uma corrente de muitos ossos curtos com Dynamic Chain e Heavy Chain (como fios ou cabos na cabeça de um personagem) girava
sem parar, mesmo com o personagem parado, e alguns elos viravam de lado de um quadro para o outro. A corrente agora perde a
energia que a simulação criava sozinha, cai e para; balançando, ela faz o chicote esperado sem os ossos girarem em volta de
si (relatório #179).

## Editor de drivers sem fechar o programa {#drivers}
@kind correcao
Abrir o menu Adicionar variável no editor de drivers fechava o programa: o tipo Propriedade de contexto não tinha nome. Agora
ele aparece no menu e a variável de contexto mostra só o caminho da propriedade da cena. No editor de atalhos, o contexto
Editor de clipe também ganhou o nome que faltava (relatório #177).
