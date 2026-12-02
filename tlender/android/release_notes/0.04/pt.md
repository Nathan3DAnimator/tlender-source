# Tlender Mobile 0.04
@date 2026-11-04
@summary A atualização pelo app funciona, a animação de abertura chegou ao celular e o texto dos nodes cabe nas caixas.

Estas são as notas da versão 0.04 do Tlender Mobile: a atualização pelo próprio app, a abertura animada e os nodes
legíveis no celular.

## Atualizar pelo app {#mobile-update}
@kind correcao
Atualizar pelo Tlender Mobile dava "A atualização não foi baixada: não foi possível ler o pacote": o celular não sabia
conferir a assinatura do pacote baixado. Agora ele baixa, confere e abre o instalador do Android (na primeira vez o
Android pede a permissão de instalar apps desta fonte). Quem está na 0.03 ou antes instala esta versão uma vez pela
página da release; as próximas chegam pelo app.

## Animação de abertura {#mobile-intro}
@kind novo
A animação do símbolo do Tlender que abre o programa no PC (as partículas, a malha, a pintura e o anel, com o nome de
cada etapa) agora aparece também ao abrir o Tlender Mobile, em tela cheia enquanto o app carrega. Tocar na tela pula.

## Texto dos nodes do tamanho certo {#node-text-scale}
@kind correcao
No celular o texto dos nodes (materiais, mundo, compositor, simulação, multidão, AnimGraph) saía umas três vezes maior
que as caixas e quebrava o desenho dos nodes. Agora o texto acompanha o zoom do editor, do tamanho das caixas e dos
campos.
