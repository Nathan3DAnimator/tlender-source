# Tlender 0.18
@date 2026-11-04
@summary O F com arestas sem face no Modo Edição e atualizações que baixam só os arquivos que mudaram.

Estas são as notas da versão 0.18. Obrigado a todos que mandaram relatórios e sugestões!

## F com arestas sem face {#fill-loose}
@kind correcao
Extrudar um vértice do cubo e apertar F com a aresta nova e uma aresta do cubo não fazia nada: as arestas sem face
ficavam de fora das ferramentas do Modo Edição. Agora o F faz a face (aqui, o triângulo), e as outras ferramentas
também enxergam as arestas sem face selecionadas.

## Atualizações menores {#delta-update}
@kind melhoria
Ao atualizar, o Tlender compara os arquivos instalados com a lista assinada da versão nova e baixa só os que mudaram e
os novos, em vez do pacote inteiro (o que não muda, como as bibliotecas do DLSS e os modelos do SAM 2, fica). Cada
arquivo é conferido; se algo não bater, ele baixa o pacote inteiro como antes. Vale a partir da próxima atualização
depois desta versão.
