# Tlender 0.14
@date 2026-10-30
@summary Os menus da Viewport 3D no cabeçalho dela, como no Blender: Exibir, Selecionar, Adicionar, Objeto e os de cada modo.

Estas são as notas da versão 0.14: os menus da vista 3D saíram da barra do topo e foram para o cabeçalho da vista, ao
lado do seletor de modo, e mudam conforme o modo.

## Menus no cabeçalho da Viewport 3D {#viewport-menus}
@kind novo
Como no Blender, cada Viewport 3D tem os seus menus logo depois do seletor de modo. Clique para abrir; com um aberto,
passar o mouse em outro troca de menu, e clicar no aberto fecha.
- Modo Objeto: Exibir, Selecionar, Adicionar, Objeto.
- Modo Edição de uma malha: os botões de vértice, aresta e face, depois Exibir, Selecionar, Adicionar, Malha, Vértice,
  Aresta, Face e UV.
- Armature: Armature no Modo Edição e Pose no Modo Pose. Curva: Curva, Pontos de controle e Segmentos.
- Modo Sculpt: Sculpt, Máscara e Face sets. Pintura de textura: Texturização.
- Numa vista estreita (uma janela flutuante, por exemplo) os menus se juntam num botão ≡, com cada um como submenu.
- A barra do topo fica como a do Blender: Arquivo, Editar, Janela, Renderizar e Ajuda.
- O F3 acha os itens desses menus, e eles podem ir para os Favoritos rápidos (Q).
![O menu Objeto no cabeçalho da vista](menu_objeto.png)
![Modo Edição: Exibir, Selecionar, Adicionar, Malha, Vértice, Aresta, Face e UV](menu_edicao.png)

## Menu Selecionar {#select-menu}
@kind melhoria
- Modo Objeto: Selecionar tudo por tipo, Selecionar câmera ativa e Selecionar agrupados (filhos, filhos imediatos, pai,
  tipo, coleção), como no Blender.
- Modo Edição: Aumentar e Diminuir seleção, Selecionar ligados, Selecionar semelhantes, Selecionar loops, arestas vivas,
  faces planas ligadas e Desmarcar alternados, num lugar só.
- Pose e Edição de armature: Selecionar espelho.

## Menus Exibir, Objeto e Aresta mais completos {#more-items}
@kind melhoria
- Exibir: Barra de ferramentas (T), Painel lateral (N), Câmeras, Ponto de vista, Navegação (orbitar, primeira pessoa) e
  Área.
- Objeto: Transformar, Duplicar objetos, Asset, Coleção (mover, ligar, nova) e Animação, além do que já tinha.
- Aresta: Bevel das arestas e Loop Cut e deslizar.
