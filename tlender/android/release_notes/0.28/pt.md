# Tlender Mobile 0.28
@date 2026-11-23
@summary Limites que param o G/R/S, ossos selecionados bem visíveis, correntes de física que não pulam ao colidir e fur que segue as mãos.

Estas são as notas da versão 0.28 do Tlender Mobile, as mesmas do Tlender 0.46 do PC.

## Limites que param o G, R, S e o manipulador {#limites}
@kind correcao
Com um Limit Location, Rotation ou Scale num osso ou objeto, arrastar além do limite deixava o valor passar, mesmo com o
visual parado no limite; para voltar era preciso arrastar todo o excesso de volta. Agora os três limites têm a opção
**Afetar transformação** (a Affect Transform do Blender), ligada por padrão: o G, R, S, o manipulador e os valores
digitados param o valor no limite, e voltar responde na hora. Uma cena antiga com o valor já além do limite volta sem
atraso no primeiro arrasto, e o X espelhado respeita os limites do osso do outro lado. Desligada, o valor passa e só o
resultado é preso, como o padrão do Blender. A opção vem e vai no .blend.

## Ossos selecionados bem visíveis {#selecao}
@kind melhoria
Nem sempre dava para saber qual osso ou controle estava selecionado. Nos Modos Pose e Edição os fios dos selecionados
ficam mais grossos (também nas formas de controle personalizadas, que antes não mudavam) e, com cor de tema, o
selecionado fica mais claro e o ativo mais ainda. Os fios que aparecem através das malhas também engrossam.

## Correntes de física que não pulam ao colidir {#colisao}
@kind correcao
Um fio em Cadeia dinâmica (Heavy Chain) colidindo com malhas pulava de um lado para o outro e, em cadeia, a corrente
inteira desandava; perto de uma esfera parada ele ficava girando em volta dela sem parar. O empurrão para fora da malha
virava velocidade e quicava, e ainda chicoteava o elo de cima. Agora o contato tira a velocidade para dentro do que bateu
e tem um pouco de atrito, a parte do elo perto de uma cabeça já encostada no corpo pode ficar encostada, e elos
compridos e movimentos rápidos são testados em mais pontos. Num personagem com dois fios colidindo com o corpo:

| Medida | Antes | Agora |
|---|---|---|
| Elos girando mais de 60° de um quadro para o outro | 420 | 0 |
| Maior giro de um elo num quadro | 175° | 55° |

O custo da simulação ficou igual.

## Fur que segue as mãos {#fur}
@kind correcao
O fur de uma malha com Subdivision antes do Armature (as mãos de vários personagens do .blend) ficava parado no lugar de
repouso, no ar, enquanto a mão se mexia. Agora o fur segue a pose dessa malha na vista, no Tempo real e no render.

## Exportar para a Rivora Engine {#rasset}
@kind correcao
Na exportação para a Rivora Engine (.rasset), as peças presas a um osso (Parent > Bone, direto ou por objetos acima) saem
presas ao osso, e as malhas fora do render e as formas de controle do rig ficam de fora.
