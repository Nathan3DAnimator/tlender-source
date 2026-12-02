# Tlender 0.29
@date 2026-11-19
@summary Mocap por vídeo: corpo, mãos e rosto a partir de vídeos, da webcam, do celular ou de várias câmeras ao mesmo tempo, aplicados em qualquer personagem. Exportar para a Rivora Engine, seleção por caixa como no Blender e texturas que se atualizam sozinhas.

Estas são as notas da versão 0.29: o Tlender ganhou captura de movimento por vídeo, sem roupa especial nem marcadores.

## Mocap por vídeo {#mocap}
@kind novo
A nova aba **Mocap** leva do vídeo à animação em 6 passos: Fontes, Sincronizar, Calibrar, Rastrear, Limpar e Aplicar.
"Fazer tudo" roda os seis seguidos; cada passo pode ser refeito sem perder os outros. Corpo, mãos e rosto funcionam
juntos ou separados. As redes neurais (todas com licença comercial) são baixadas no primeiro uso.

## Várias câmeras, celular e drone {#mocap-sources}
@kind novo
Arraste vídeos para a aba, use a webcam ou filme com o celular: o celular vira uma câmera do PC pelo Wi-Fi, lendo um QR
code. Vários ângulos ao mesmo tempo (celulares, câmeras, um drone voando) são sincronizados sozinhos pelo som, pela luz e
pelo movimento, e as câmeras são calibradas pelo próprio corpo do ator. Com 4 câmeras e um drone, o erro do esqueleto fica
em torno de 2,3 cm. Uma câmera só também funciona, inclusive ao vivo (cerca de 80 quadros por segundo).

## Rosto em shape keys, ossos ou controles {#mocap-face}
@kind novo
O rosto sai nas 52 expressões ARKit e vai para o personagem do jeito que ele foi feito: shape keys (nomes ARKit ou
outros), ossos reais do rosto, rigs mistos e rigs com controles. O tipo é detectado sozinho e o mapa pode ser ajustado
com curvas por expressão.

## Mãos e dedos {#mocap-hands}
@kind novo
Os dedos são rastreados com a mão, por uma ou várias câmeras, e seguem para os dedos do personagem.

## Limpeza e aplicação em qualquer personagem {#mocap-apply}
@kind novo
A limpeza guarda os golpes rápidos, trava os pés no chão (o pé escorrega 9 vezes menos), corrige o equilíbrio e faz
ponte sobre um trecho ruim. Aplicar grava numa camada de animação nova, no esqueleto pronto "Mocap Tlender" ou em qualquer
personagem com definição de personagem (Mixamo, Unreal, CC, auto-rig, Rigify), respeitando as proporções e os contatos dos
pés.

## Exportar para a Rivora Engine (.tlend) {#tlend-engine}
@kind novo
Arquivo > Exportar > Rivora Engine (.tlend) grava o arquivo com o que a Rivora Engine não refaz sozinha: as malhas com os
modificadores aplicados (Bevel, Boolean, Geometry Nodes...) e os nós que dependem da malha (AO, Bevel, Aramado) e os
materiais próprios do Tlender (Água, Terra, Lava...) assados em imagens.

## Seleção por caixa como no Blender {#box-select}
@kind correcao
A seleção por caixa, laço ou círculo só pegava um objeto quando passava pelo pivô dele. Agora pega qualquer parte visível
do objeto; um objeto escondido atrás de outro só entra com o Raio X ligado.

## Texturas que se atualizam sozinhas {#texture-reload}
@kind melhoria
Uma textura exportada de novo por outro programa (Substance, Photoshop...) se atualiza no Tlender sozinha, sem reabrir o
arquivo.

## Cores dos ossos só no Modo Pose {#bone-colors}
@kind melhoria
No Modo Objeto o rig aparece na cor neutra, e dá para ver o modo só de olhar. Para ver as cores fora do Modo Pose, ligue
"Cores dos ossos fora do Modo Pose" nas sobreposições dos ossos.

## Abrir mais rápido {#startup}
@kind desempenho
Os módulos da GPU da simulação de líquido, partículas, terreno, pele, cabelo e pintura de textura passam a ficar guardados
no disco e um deles compila em segundo plano: a abertura até a tela pronta caiu de cerca de 7 s para 2,4 s.
