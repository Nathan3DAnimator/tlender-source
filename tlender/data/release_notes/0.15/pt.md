# Tlender 0.15
@date 2026-10-31
@summary Vertex Paint, as cores de vértice dos arquivos do Blender e os modificadores Mask, Surface Deform e Mesh Deform.

Estas são as notas da versão 0.15: o Modo Pintura de vértices, os atributos de cor (importados do Blender, pintados,
lidos pelos materiais e levados pelos modificadores) e três modificadores novos que os arquivos do Blender usam.

## Modo Pintura de vértices {#vertex-paint}
@kind novo
Como no Blender: com uma malha ativa, Ctrl+Tab abre a roda de modos com o Modo Pintura de vértices (também no seletor de
modo do cabeçalho). O pincel pinta o atributo de cor ativo; sem nenhum, o modo cria "Color", branco.
- Ferramentas Desenhar, Desfocar, Média e Borrar; Desenhar mistura com Misturar, Adicionar, Subtrair, Multiplicar,
  Clarear, Escurecer, Apagar alfa e Adicionar alfa.
- Cor principal e segunda cor (trocar com <>), F muda o raio, Shift+F a força, S ou Ctrl+clique direito amostra a cor
  da superfície, Shift+K preenche a malha inteira.
- Só frente, Máscara de faces (só as faces selecionadas no Modo Edição) e Acumular.
- No Sólido a malha mostra as cores que você pinta; cada traço é um passo do desfazer.
![Pintando a camisa no Modo Pintura de vértices](vertex_paint.png)

## Atributos de cor {#color-attributes}
@kind novo
- Propriedades > Dados da malha > Atributos de cor: a lista da malha; clique para deixar um ativo, clique duplo renomeia,
  + adiciona e a lixeira remove.
- O node Atributo de cor (vazio: o ativo) e o node Atributo leem as cores no render, na vista Renderizada e agora também
  na Prévia do material.
- Os modificadores levam as cores junto: Mirror, Subdivision, Solidify, Array, Bevel, Boolean, Weld e os outros.

## Modelos do Blender com cores de vértice {#blend-colors}
@kind correcao
O relatório "Problema com esse modelo": o personagem importado vinha cinza porque os materiais dele tiram a cor das cores
de vértice (pintadas no Vertex Paint do Blender), que o importador não lia. Agora os atributos de cor entram na
importação (cores em bytes convertidas como no Blender, o atributo padrão primeiro) e o personagem fica igual ao Cycles.
- Objetos escondidos no render no Blender (a caixa do rig, cortadores) ficam fora do render, e os mostrados como Aramado
  ou Caixa entram assim.
![O modelo do relatório renderizado no Tlender](policial.png)

## Modificadores Mask, Surface Deform e Mesh Deform {#new-modifiers}
@kind novo
As sugestões dos modificadores que faltavam, também na importação e na exportação do .blend.
- Mask: mostra só os vértices de um grupo de vértices (ou dos grupos dos ossos selecionados de uma armature), com limiar
  e inverter.
- Surface Deform: a malha segue a superfície de outro objeto (roupa sobre o corpo). Vincular guarda o lugar de cada
  vértice nas faces mais próximas do alvo em repouso; Decaimento, Força e grupo de vértices. Numa roupa sobre um corpo
  com rig, o resultado é igual ao do Blender.
- Mesh Deform: uma gaiola fechada deforma a malha de dentro (coordenadas de valor médio; as do Blender são harmônicas e
  ficam bem próximas).
