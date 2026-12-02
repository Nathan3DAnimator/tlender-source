# Tlender 0.17
@date 2026-11-04
@summary O F do Modo Edição como o do Blender, arestas sem face que selecionam, a opção de receber as versões Beta, R e S no Graph Editor e os relatórios de 03/11.

Estas são as notas da versão 0.17, feita a partir dos relatórios e sugestões que vocês mandaram em 03/11. Obrigado a
todos que enviaram!

## O F preenche como no Blender {#fill}
@kind melhoria
O relatório "Modo de Edição não suporta F para Fill" e o pedido de deixar o F igual ao do Blender.
- Uma aresta de borda: o F faz a face com as arestas vizinhas da borda e deixa a aresta da frente selecionada, para o
  próximo F continuar fechando o buraco (como o F2 do Blender).
- Vários loops fechados de uma vez: uma face em cada (vários buracos com um F só).
- Duas arestas ou correntes separadas: a face entre elas, ligando as pontas sem cruzar. Uma corrente e um vértice fora
  dela: a face passa pelo vértice.
- Redes de arestas com galhos: uma face em cada espaço fechado, sem cobrir o contorno de fora, todas viradas para o
  mesmo lado.
- Duas ou mais faces selecionadas viram uma só, e o F não cria mais uma face em cima de outra que já existe.

## Arestas sem face no Modo Edição {#loose-edges}
@kind melhoria
As arestas que não fazem parte de nenhuma face (feitas com o F em dois vértices ou extrudando vértices) agora são
editadas como as outras.
- Selecione com clique, caixa, L e Alt+clique (que pega a corrente de arestas soltas inteira).
- Ficam com a cor de seleção quando selecionadas, e o F usa essas arestas para fazer faces.

## Usar a versão Beta do Tlender {#beta-channel}
@kind novo
Em Preferências > Interface, a opção Usar a versão Beta do Tlender.
- Marcada: o Tlender oferece também as versões Beta (as que terminam em _b), quando forem mais novas que a sua.
- Desmarcada: só as versões de Release. Se você estiver numa Beta, ele oferece voltar para a Release.
- Ao mudar a opção, ele procura de novo na hora.

## Girar e escalar keys no Graph Editor {#graph-rotate-scale}
@kind novo
O relatório "R no Graph Editor": R gira e S escala as keys e as alças selecionadas, como no Blender, em volta do pivô
escolhido no cabeçalho (centro da caixa, cursor 2D ou centros individuais). Clique ou Enter confirma; botão direito ou
Esc cancela.

## GG num vértice desliza para qualquer lado {#vertex-slide}
@kind melhoria
O relatório sobre o GG no vértice: ele só deslizava pela primeira aresta. Agora a aresta segue a direção do mouse, como
o Vertex Slide do Blender.

## Cabeçalho com rolagem {#header-scroll}
@kind melhoria
Em telas pequenas, o cabeçalho mais largo que a área rola de lado com a rodinha ou o botão do meio do mouse, como no
Blender.

## Correções {#fixes}
@kind correcao
- Arrastar uma key por cima de outra apagava a de baixo; agora as duas ficam enquanto você arrasta e só a que você
  soltou fica no lugar (Timeline, Dope Sheet e Graph Editor).
- O programa podia fechar na aba Texturing (seleção por ID).
