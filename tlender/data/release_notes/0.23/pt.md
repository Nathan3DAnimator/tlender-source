# Tlender 0.23
@date 2026-11-12
@summary Pose por arrasto natural em qualquer rig, tudo animável com drivers, cortes de câmera e a timeline lisa em cenas pesadas.

Estas são as notas da versão 0.23, a maior até agora: tudo o que entrou desde a 0.22.

## Pose por arrasto natural, em qualquer rig {#pose-drag}
@kind novo
Arraste a mão, o pé, o quadril ou a cabeça e o corpo inteiro acompanha. O Tlender reconhece o rig de onde ele veio
(Auto-Rig Pro, Rigify, AdvancedSkeleton, Mixamo/HumanIK, Unreal/MetaHuman, VRoid, Character Creator, Daz, Biped, CAT,
MakeHuman e outros) e posa pelos controles do próprio rig, inclusive os membros em IK. A perna e o braço giram no quadril
e no ombro, o pé plantado deixa o calcanhar subir, arrastar o quadril agacha sem girar o corpo e uma solução que daria
um salto é refeita a partir da pose anterior: sem torções irreais nem joelho virando. Um rig não reconhecido é definido
em 7 cliques (Definir passo a passo).

## Tudo animável, com drivers {#animate-everything}
@kind novo
Qualquer campo com valor recebe keyframe e driver: números, caixas de marcar, listas, cores, entradas dos nodes dos
materiais e do Mundo, modificadores, câmera, luz e render. I insere a key sobre o campo, Alt+I apaga, Ctrl+D adiciona um
driver, e o menu do botão direito tem o resto. Os campos ficam com as cores do Blender (amarelo, verde, laranja, roxo), as
curvas aparecem no Dope Sheet e no Editor de gráficos e vão e voltam pelo .blend com os caminhos de dados do Blender.

## Cortes de câmera {#camera-cuts}
@kind novo
Ctrl+B na linha do tempo (e no Dope Sheet, Editor de gráficos e NLA) liga a câmera ativa ao marcador do quadro atual. A
cena troca de câmera nos marcadores ao tocar, ao arrastar a agulha, na vista da câmera e no render, como no Blender. Os
cortes vão e voltam pelo .blend.

## Timeline lisa em cenas pesadas {#smooth-timeline}
@kind desempenho
Arrastar a agulha não deixa mais partes do personagem soltas: as malhas com modificadores andam no mesmo quadro do rig.
As pilhas de modificadores ficaram bem mais rápidas (cópias ligadas, Solidify, pilha sem mudança), e numa cena animada
pesada a reprodução foi de 17 para 55 a 72 quadros por segundo. Abrir essa cena também ficou mais rápido: as texturas
dos materiais são lidas juntas, e o primeiro quadro caiu de 25 a 31 s para 10 a 17 s.

## Perfis de interface {#interface-profiles}
@kind novo
O Tlender pode ficar com as teclas, o mouse, os nomes, os menus e os painéis de outro programa (Blender, Maya, Unreal
Engine, Cinema 4D, Houdini, Source Filmmaker), trocando no seletor do alto da janela. O perfil Maya tem Shelf, Channel Box,
Hotbox, marking menus, Attribute Editor, pivôs separados e histórico de construção. A busca de comandos acha pelo nome de
outros programas, e a Configuração rápida pergunta de qual programa você vem.

## Pose e movimento {#motion}
@kind novo
Definição de personagem com analisador automático, tela de correspondência, Retarget por papéis, BVH, biblioteca de
esqueletos, Motion Check, travas no tempo, trilha editável, captura ao vivo de rosto e corpo (VMC), lip sync em português,
corretivas por pose, camadas de pesos, voxel bind e cache de reprodução dos rigs.

## Produção {#production}
@kind novo
Shots e takes com fila de render que continua de onde parou, painel do episódio, referências com namespaces e render pela
linha de comando (`--render`, `--queue`, `--shots`, `--bake`). Scripts em Python (com um Python instalado), Editor de
texto e Console Python.

## Simulação e efeitos {#sim-vfx}
@kind novo
Whitewater na GPU, oceano FFT com rastro de barco, receitas de VFX de um clique, fumaça dirigida (forma-alvo e pincel de
velocidade), fogo como fonte de luz, tecido que rasga, multidão que foge do fogo e da água, colisores por SDF na GPU e
flipbooks de gases para jogos.

## Modelagem e Geometry Nodes {#modeling}
@kind novo
Geometry Nodes com Planilha, Wrangle, zonas de repetição e de simulação, e ida e volta no .blend. Texto 3D, Loft, Spline
Wrap, deformadores de estúdio (Nonlinear, Cluster, Soft Mod, Delta Mush, Wire), Decimate, Remesh, Shrinkwrap, Lattice,
camadas de escultura, Polypaint, aba Lookdev e Grafo de texturas.

## Arquivos {#files}
@kind melhoria
USD em camadas, MaterialX e OpenPBR; Alembic e USD mais completos; .blend do Blender 2.7x e .blend pesados mais rápidos;
exportar para a Rivora Engine (.rasset); After Effects e OpenTimelineIO.

## Render e cor {#render}
@kind novo
Vistas ACES 1.3 e 2.0, Deep EXR, Cryptomatte, película fina do Principled BSDF, passe de volume, motion blur das
simulações e rolling shutter da filmagem.

## Correções {#fixes}
@kind correcao
Apagar o meta-rig depois de gerar o rig não fecha mais o programa. A faixa "Digitando:" do celular não aparece mais no PC.
Arrastar por várias caixas de marcar, o Editor de texto depois de Executar script, desfazer de shape keys, Light Linking
no Tempo real e o alfa do Compositor foram corrigidos. O pacote leva as licenças das bibliotecas usadas na pasta
`licenses`.
