# Tlender Mobile 0.20
@date 2026-11-21
@summary Rosto do mocap em personagens só com mandíbula, olhos e pálpebras; o Retarget respeita os Limit Rotation e Limit Location do rig.

Estas são as notas da versão 0.20 do Tlender Mobile: o rosto do mocap em qualquer personagem e os limites do rig.

## Rosto em personagens com partes {#rosto-partes}
@kind novo
Personagem que tem só parte do rosto (a mandíbula, os olhos e as pálpebras em ossos, sem lábios nem shape keys) recebe o
rosto do mocap no que tem: a boca abre pela mandíbula, os olhos olham para os lados e para cima e para baixo como no vídeo,
e as pálpebras piscam e apertam. O ângulo de fechar das pálpebras é medido no próprio rig. Shape keys de expressão junto com
olhos por osso (como nos personagens da série) também entram. O que o personagem não tem vai para a parte mais perto
(fechar a boca pela mandíbula, o meio da sobrancelha pelos lados).

## Limites do rig no Retarget {#limites-rig}
@kind novo
Quando um osso do personagem tem **Limit Rotation** ou **Limit Location** (em espaço local), o Retarget, o bake e o rosto
gravam as keys dentro desses limites, como o rig faria: nenhuma key passa do limite e os ossos de baixo compensam o que o
de cima não pôde fazer. Um slider de painel de rosto para no seu fim, e um olho para onde o controle permite.
