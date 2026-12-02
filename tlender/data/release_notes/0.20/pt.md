# Tlender 0.20
@date 2026-11-04
@summary Biblioteca de poses, seleção circular, fundo transparente, anti-aliasing, rigs mecânicos, silhueta no seletor, links do .blend e Gaussian splats.

Estas são as notas da versão 0.20, feita das sugestões que vocês mandaram. Obrigado!

## Seleção circular (C) {#circle-select}
@kind novo
Como no Blender: C na viewport mostra um círculo que pinta a seleção ao arrastar com o botão esquerdo; Shift ou o botão
do meio apagam, a roda ou +/- mudam o tamanho e o botão direito, Esc ou Enter saem. Vale para vértices, arestas e faces
(todos os objetos no Modo Edição), ossos (o círculo pega o corpo do osso) e objetos. Também em Selecionar > Seleção
circular. (Sugestão #106.)

## Fundo transparente {#film-transparent}
@kind novo
Render > Filme e pixels > Transparente, igual ao Film > Transparent do Blender: o World continua iluminando a cena, mas
não aparece atrás dela. Funciona no Ray Tracing, no Render X e no Tempo real, no render final e na vista Renderizada;
a janela do render mostra um xadrez atrás, e PNG, EXR, TIFF e WebP em RGBA guardam o alfa. Arquivos do Blender com a
opção ligada abrem com ela. (Sugestão #90.)

## Anti-aliasing da viewport {#viewport-aa}
@kind melhoria
As bordas da viewport e da interface agora são suavizadas (multisampling 4x por padrão). Em Preferências > Viewport >
Qualidade > Anti-aliasing dá para escolher Desligado, 2x, 4x ou 8x; a troca vale ao abrir o Tlender de novo.
(Sugestões #79 e #80.)

## Biblioteca de poses {#pose-library}
@kind novo
Um editor novo, na aba Animation ao lado do Editor de gráficos (e em Animação no menu de editores): as poses guardadas
como miniaturas pela câmera da cena. Mostra todas as poses do arquivo ou só as do personagem selecionado, filtra pela
origem (Animação, de um plano, ou Rigging, entregue com o rig) e pelo nome, e aplica com mistura, espelhada e só nos
ossos selecionados. O botão direito seleciona os ossos da pose, renomeia, muda a origem e liga a pose ao personagem.
(Sugestão #102.)

## Silhueta no seletor de personagem {#picker-silhouette}
@kind melhoria
O Character Picker mostra a silhueta do personagem atrás dos botões (de frente e de lado) e uma linha fina de cada botão
até o osso que ele move. O botão Exibir liga e desliga as duas e muda a cor da silhueta, e isso fica salvo com o rig.
Os botões ganharam as formas Triângulo e Hexágono. O quadro dos Controles faciais mostra a cabeça de verdade no lugar da
elipse. (Sugestão #101.)

## Rigs mecânicos prontos {#mech-rigs}
@kind novo
Adicionar > Armature > Mecânico: Pistão (cilindro e haste que se esticam e giram entre dois controles), Engrenagens (girar
a primeira gira as outras na proporção dos dentes), Corrente (elos ao longo de uma curva com quatro controles) e Cabo
(um tubo flexível com três controles). Tudo feito de restrições e drivers comuns, para o rigger editar. (Sugestão #92.)

## Menu de editores organizado {#editor-menu}
@kind melhoria
Preferências > Personalizar > Menu de editores: o menu de tipos de editor pode ficar como sempre, por função (Animadores,
Modelagem, Texturização, VFX, Simulação, Geral) ou do seu jeito, com os seus grupos, nomes e ordem. Um editor que ficar
fora de todos os grupos aparece em Outros, para nada sumir. (Sugestão #81.)

## Links do .blend: objetos e overrides {#blend-links}
@kind melhoria
Cenas do Blender com objetos linkados direto de outro .blend agora trazem esses objetos, e os personagens com Library
Override (o rig linkado e posado na cena) chegam com a malha e a armature da biblioteca e com a pose, o lugar e a
animação feitos na cena. As bibliotecas são procuradas como as coleções linkadas da 0.16. (Sugestão #82.)

## Gaussian splats {#gaussian-splats}
@kind novo
Importar > PLY lê arquivos de Gaussian Splatting (3DGS): cada ponto vira um splat com a sua cor, opacidade, tamanho e
rotação, desenhado na viewport do fundo para a frente e misturado com as malhas pela profundidade. Propriedades do objeto
> Gaussian splats liga, desliga e muda o tamanho. A cor que muda com o ângulo de vista ainda fica de fora, e o render
final ainda não mostra os splats. (Sugestão #73.)

## Origem dos relatórios {#report-origin}
@kind melhoria
As janelas de envio de bug, crash e sugestão agora avisam que junto com o envio vão o estado e o país de onde você está,
aproximados (sem o IP nem a cidade).

## Animação mais rápida com texturas {#anim-speed}
@kind desempenho
Tocar a timeline e mover os controles da rig ficou bem mais leve, principalmente com a viewport em Sólido > Textura:
o personagem deformado agora usa o skinning na GPU também com as texturas (antes cada malha era deformada na CPU e
enviada inteira a cada quadro). Num personagem de 130 mil triângulos na aba Animation, de 19 para cerca de 80 quadros por
segundo. A Linha do tempo de animação, a Dope Sheet, o Editor de gráficos e o Seletor de personagem também ficaram
muito mais rápidos com rigs grandes. (Relatório #107.)

## Tempo real perto do modelo {#rt-near}
@kind correcao
Chegando perto de um personagem na vista Renderizada do Tempo real, o FPS caía muito: cada pixel coberto traça a sua
luz. A Resolução da viewport Automática agora baixa a resolução interna de uma vez (antes levava uns 2 segundos) e volta
a subir quando você se afasta (antes podia ficar presa na metade). Com uma resolução fixa que a GPU não aguenta, o
painel do Tempo real avisa e tem o botão Usar Automática. A iluminação indireta também ficou um pouco mais leve.
(Relatório #88.)
