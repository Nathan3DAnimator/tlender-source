# Tlender 0.25
@date 2026-11-13
@summary Modelagem e animação revistas: uma barra por categorias, ferramentas novas do mercado, barras do animador por etapa, espaços no mundo, desenho 2D, física e ícones novos em dois tons.

Estas são as notas da versão 0.25: a modelagem e a animação revistas para ficarem mais profissionais e mais fáceis de
entender, com o melhor de outros programas e ícones novos.

## Uma barra de modelagem por categorias {#modeling-bar}
@kind melhoria
No Modo Edição as duas barras viraram uma só, sem ferramenta repetida, dividida em Extrudar e criar, Cortar, Arestas e
bordas, Deformar e Limpar e juntar. No Modo Objeto o grupo Modelagem (booleanos, corte desenhado, modificadores rápidos,
unir) aparece em todas as abas. A dica de cada ferramenta diz o que ela faz e como usar, a barra de status mostra o passo
seguinte, o valor digitado aparece na vista e Shift+Q abre a pizza de modelagem.

## Ferramentas de corte e topologia {#modeling-cut}
@kind novo
Multi-Cut (cortar ponto a ponto e inserir loops, com encaixe a cada 1/4), Connect, Smart Extrude (para fora se funde,
para dentro corta), Fechar furo passando o mouse sobre ele, Costurar duas bordas abertas e Solda no alvo arrastando um
vértice sobre o outro.

## Chanfros e deformação {#modeling-bevel}
@kind novo
Press Pull (a ação muda pela seleção), Mudar bevel depois de feito (largura, chanfro ou filete, Quad Chamfer), Desfazer
bevel, falloff linear com Twist e Taper, e o centro da ação escolhido com um clique na malha.

## Animação organizada por etapa {#anim-stages}
@kind melhoria
As barras de animação seguem o trabalho do animador: Bloquear, Spline e Polir, com a etapa na barra de status. As
ferramentas de personagem ficam à vista, as dicas explicam cada ferramenta, os sliders mostram o valor na vista e Alt+K
abre a pizza do animador.

## Espaços e transformação no mundo {#anim-spaces}
@kind novo
Trocar o espaço de um controle sem pulo, espaço temporário de ida e volta, copiar e colar a posição no mundo (também
espelhada), travar no mundo (pé no chão, mão na mesa), grupos de keys e smart bake só nas keys.

## Ver melhor o movimento {#anim-visual}
@kind novo
Desenho 2D por quadro sobre a vista (lápis, setas e texto, que podem sair no playblast), editor de fantasmas, rastreador
de arcos de qualquer ponto da malha, gráfico de espaçamento e ajuda de física com o centro de massa e a parábola dos
saltos.

## Ícones novos {#icons}
@kind melhoria
Os ícones da modelagem e da animação foram redesenhados em dois tons: cada ferramenta tem um desenho próprio, com o que
ela muda (o vértice, a aresta, a face, a key, a curva) em laranja.
