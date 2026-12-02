# Tlender 0.19
@date 2026-11-04
@summary A Linha do tempo de animação reorganizada: ferramentas em grupos coloridos com ícones e uma coluna de nomes.

Estas são as notas da versão 0.19. Obrigado a todos que mandaram relatórios e sugestões!

## Linha do tempo de animação organizada {#animtl-groups}
@kind melhoria
As ferramentas da Linha do tempo de animação estavam todas misturadas em três linhas de botões. Agora ficam numa linha
só, em grupos com cor e nome: Mistura (violeta), Keys (azul), Tempo (laranja), Pose (verde), Tipo (rosa), Vista
(ciano), Marcadores (amarelo) e Saída (vermelho, o Playblast). Cada ferramenta virou um ícone na cor do seu grupo, e os
interruptores ligados ficam preenchidos com essa cor. Os campos e caixinhas que ficavam soltos (quadros do Retime, do
Escalonar e do Overlap, tolerância do redutor, keys a cada N quadros, Degraus, Ciclo...) foram para o menu ▾ de cada
grupo, e o tooltip de cada ferramenta mostra o valor que ela vai usar. Em áreas estreitas os nomes dos grupos somem e
cada grupo passa inteiro para a linha de baixo. (Sugestão #85.)

## Coluna de nomes ao lado das keys {#animtl-names}
@kind melhoria
À esquerda das keys há agora uma coluna com o quadro atual, a linha Resumo, cada osso ou objeto animado com o seu ícone
e os Marcadores. Antes o nome ficava desenhado por cima das keys. Clicar num nome seleciona todas as keys daquele osso
ou objeto (Shift soma); clicar em Resumo seleciona todas.
