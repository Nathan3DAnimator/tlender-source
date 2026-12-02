# Tlender 0.22
@date 2026-11-10
@summary Líquidos e gases em voxels, estilo Minecraft, e o Tlender fecha na hora, sem travar.

Estas são as notas da versão 0.22: a simulação de fluidos em voxels e uma correção ao fechar o programa no PC.

## Líquidos e gases em voxels, estilo Minecraft {#voxel-fluids}
@kind novo
Uma simulação nova na aba Física, **Voxels**: água, lava, fumaça e gases simulados bloco a bloco, como no Minecraft. Uma
caixa vira o mundo de blocos (a malha dela mostra os blocos de cada quadro, com o topo inclinado da água do Minecraft),
outras malhas viram fontes, e toda malha visível dentro da caixa é sólida. A água segue as regras do Minecraft: a fonte
nunca acaba, cada bloco que escorre perde um nível até 7 blocos, cai reto, procura a descida mais perto e duas fontes
viram uma terceira (água infinita). A regra por massa guarda o volume e enche uma bacia por igual. O gás sobe (ou
desce, se for pesado), se espalha e some. Tudo é determinístico, toca em tempo real (64³ blocos a ~10 ms por quadro),
fica no cache e tem bake. Prontos em Adicionar > Simulação > Voxels (cascata, lago enchendo, lava, fumaça, gás pesado,
fonte termal, água infinita) e em Objeto > Efeitos rápidos.

## Fechar sem travar {#close-no-freeze}
@kind correcao
Depois de uma atualização, o Tlender prepara em segundo plano os kernels da GPU do Tempo real, e o driver pode levar
minutos nisso. Se você fechava o programa nesse meio-tempo, a janela ficava parada em "Não está respondendo" por até um
minuto e meio, esperando o driver terminar. Agora a janela some assim que você manda fechar e o programa sai em poucos
segundos. Os kernels que já ficaram prontos continuam guardados, e o resto é preparado na próxima vez que você abrir.
