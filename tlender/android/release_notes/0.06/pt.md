# Tlender Mobile 0.06
@date 2026-11-10
@summary Líquidos e gases em voxels, estilo Minecraft.

Estas são as notas da versão 0.06 do Tlender Mobile: a simulação de fluidos em voxels, a mesma do PC.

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
