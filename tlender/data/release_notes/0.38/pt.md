# Tlender 0.38
@date 2026-11-21
@summary Rosto do mocap em personagens só com mandíbula, olhos e pálpebras; o Retarget respeita os Limit Rotation e Limit Location do rig; na aba Mocap, cada vídeo pode ser Só corpo, Só rosto ou Corpo e rosto.

Estas são as notas da versão 0.38: o rosto do mocap em qualquer personagem e um vídeo só para o rosto.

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

## Só corpo, Só rosto, Corpo e rosto {#videos-rosto}
@kind novo
Na lista de vídeos da aba Mocap, cada vídeo tem agora o que dele é usado: **Corpo e rosto** (como antes), **Só corpo** (o
rosto dele não entra) ou **Só rosto**. Grave o corpo numa câmera e o rosto de perto em outra: o vídeo Só rosto não
reconstrói o corpo, entra no grupo do corpo ("Rosto de: ...") e é sincronizado pelo som ou por um atraso à mão. A parte
Rosto mostra de qual vídeo vem o rosto e com qual atraso.
