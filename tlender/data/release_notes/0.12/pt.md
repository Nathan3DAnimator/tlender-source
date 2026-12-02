# Tlender 0.12
@date 2026-10-29
@summary Rigs do Auto Rig Pro iguais ao Blender, a armature selecionada pelas formas dos ossos, o Propriedades de volta na lista de editores e kernels compilando em mais threads.

Estas são as notas da versão 0.12, com as correções dos relatórios e sugestões enviados pelo programa.

## Rigs do Auto Rig Pro iguais ao Blender {#arp}
@kind correcao
As pernas e os braços dos rigs do Auto Rig Pro dobravam para o lado errado assim que você mexia nos controles. O
Auto Rig Pro gira o polo da IK por um driver, e esse driver não era importado. Agora ele é importado, e os rigs testados
batem com o Blender em qualquer pose.

| Rig (Auto Rig Pro) | Antes | Agora |
|---|---|---|
| Woman-3: maior diferença numa pose | 36 cm | 0,4 mm |
| Tiger: maior diferença numa pose | 37 cm | 0,36 mm |

## Selecionar a armature pelas formas dos ossos {#armature-pick}
@kind melhoria
No Modo Objeto, clicar em qualquer forma de osso seleciona a armature: as custom shapes, os controles e o corpo do
osso. Antes só valia clicar bem em cima da linha do osso, e o clique quase sempre pegava a malha. Um osso dentro do
corpo continua atrás da malha, como no Blender.

## Propriedades de volta na lista de editores {#editor-menu}
@kind correcao
O menu de tipo de editor aberto numa área do lado direito ficava cortado, e a coluna com o Outliner e o Propriedades
ficava fora da tela. Agora o menu sempre cabe na janela, e os editores estão separados em grupos menores: Geral, Dados,
Nodes, Animação, Vídeo, Texturização e Ajuda.

## Orbitar em torno da seleção no Modo Edição {#orbit}
@kind correcao
No Modo Edição de um personagem com rig, orbitar em torno da seleção e enquadrar a seleção usam os vértices onde a vista
os mostra (deformados pelo rig), e não a malha sem deformação.

## Kernels da GPU compilando em mais threads {#kernels}
@kind melhoria
A compilação dos kernels da GPU, que acontece na primeira abertura depois de uma atualização, agora usa de 3 a 8
threads, conforme a CPU e a memória livre. Antes eram sempre 3. Em PCs com muitos núcleos, a primeira abertura deve
ficar mais curta.
