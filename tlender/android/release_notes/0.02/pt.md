# Tlender Mobile 0.02
@date 2026-11-04
@summary Biblioteca de poses, seleção circular, fundo transparente, anti-aliasing, rigs mecânicos, silhueta no seletor, links do .blend e Gaussian splats.

Estas são as notas da versão 0.02 do Tlender Mobile: as novidades da 0.20 do PC e o vídeo nas texturas. Obrigado pelas sugestões!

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

## Vídeo nas texturas {#mobile-video}
@kind novo
O node Image Texture, as imagens de referência e o Editor de imagem agora tocam vídeos também no Android (MP4, MOV, MKV,
WebM... o que o aparelho decodificar), junto com a timeline, como no PC. (Sugestão #77.)

## Seleção circular na Barra de toque {#mobile-circle}
@kind novo
O botão C da Barra de toque liga a seleção circular: o dedo pinta a seleção, Shift (na barra) apaga e Esc sai.

## Origem dos relatórios {#report-origin}
@kind melhoria
As janelas de envio de bug, crash e sugestão agora avisam que junto com o envio vão o estado e o país de onde você está,
aproximados (sem o IP nem a cidade).

## Animação mais rápida com texturas {#anim-speed}
@kind desempenho
Tocar a timeline e mover os controles da rig ficou bem mais leve, principalmente com a viewport em Sólido > Textura: o
personagem deformado agora usa o skinning na GPU também com as texturas. A Linha do tempo de animação, a Dope Sheet, o
Editor de gráficos e o Seletor de personagem também ficaram muito mais rápidos com rigs grandes. (Relatório #107.)

## FPS com o aparelho deitado {#mobile-fps}
@kind desempenho
Com o celular ou tablet deitado, o Tlender refazia a imagem da tela inteira a cada quadro, e o FPS caía muito (no
emulador, de 60 para 9). Agora fica igual ao de pé. (FPS baixo no S23 Ultra.)

## Envio de relatórios e atualização automática {#mobile-net}
@kind correcao
Mandar um bug, um crash ou uma sugestão pelo Tlender Mobile dava erro: agora vai como no PC. E a atualização automática
funciona: o Tlender Mobile acha a versão nova, baixa, confere a assinatura e abre o instalador do Android (na primeira
vez o Android pede para permitir a instalação de apps pelo Tlender).

## Interface no celular {#mobile-ui}
@kind melhoria
A interface se ajusta à tela pequena: de pé, o Outliner e as Propriedades ficam embaixo da viewport (antes ficavam
espremidos ao lado); deitado, a coluna lateral fica larga o bastante para os números das Propriedades. As abas de espaço
de trabalho que não cabem viram um botão com a lista, a tela de abertura cabe na tela (com os botões em duas linhas
quando precisa) e os botões com texto longo deixam de invadir os vizinhos.

## Tempo real perto do modelo {#rt-near}
@kind correcao
Chegando perto de um personagem na vista Renderizada do Tempo real, o FPS caía muito: cada pixel coberto traça a sua
luz. A Resolução da viewport Automática agora baixa a resolução interna de uma vez (antes levava uns 2 segundos) e volta
a subir quando você se afasta (antes podia ficar presa na metade). Com uma resolução fixa que a GPU não aguenta, o
painel do Tempo real avisa e tem o botão Usar Automática. A iluminação indireta também ficou um pouco mais leve.
(Relatório #88.)
