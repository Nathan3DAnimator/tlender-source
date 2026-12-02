# Tlender Mobile 0.07
@date 2026-11-12
@summary Pose por arrasto natural em qualquer rig, tudo animável com drivers, cortes de câmera e a timeline lisa em cenas pesadas.

Estas são as notas da versão 0.07 do Tlender Mobile: as novidades do PC desde a 0.06, com o mesmo código.

## Pose por arrasto natural, em qualquer rig {#pose-drag}
@kind novo
Arraste a mão, o pé, o quadril ou a cabeça e o corpo inteiro acompanha. O Tlender reconhece o rig de onde ele veio
(Auto-Rig Pro, Rigify, Mixamo, Unreal/MetaHuman, VRoid, Character Creator, Daz e outros) e posa pelos controles do próprio
rig, inclusive os membros em IK. A perna e o braço giram no quadril e no ombro, o pé plantado deixa o calcanhar subir e
arrastar o quadril agacha sem girar o corpo: sem torções irreais nem joelho virando.

## Tudo animável, com drivers {#animate-everything}
@kind novo
Qualquer campo com valor recebe keyframe e driver: números, caixas de marcar, listas, cores, entradas dos nodes dos
materiais e do Mundo, modificadores, câmera, luz e render. No celular, um toque longo no campo abre o menu com Inserir
keyframe e Adicionar driver. As curvas aparecem no Dope Sheet e no Editor de gráficos e vão e voltam pelo .blend.

## Cortes de câmera {#camera-cuts}
@kind novo
O menu Marcador da linha do tempo (ou Ctrl+B com teclado) liga a câmera ativa ao marcador do quadro atual. A cena troca
de câmera nos marcadores ao tocar, ao arrastar a agulha, na vista da câmera e no render, como no Blender.

## Timeline lisa em cenas pesadas {#smooth-timeline}
@kind desempenho
Arrastar a agulha não deixa mais partes do personagem soltas, as pilhas de modificadores ficaram bem mais rápidas e as
texturas de uma cena são lidas juntas ao abrir.

## Mais do PC {#more}
@kind novo
Perfis de interface (Maya, Unreal Engine, Cinema 4D, Houdini, Source Filmmaker), definição de personagem e Retarget,
shots e takes, Geometry Nodes com Wrangle e zonas, Texto 3D, deformadores de estúdio, novas simulações (oceano,
whitewater, receitas de VFX, tecido que rasga), USD em camadas, ACES, Deep EXR e Cryptomatte.

## Correções {#fixes}
@kind correcao
Apagar o meta-rig depois de gerar o rig não fecha mais o programa, e desfazer agora volta as shape keys. O aplicativo
leva as licenças das bibliotecas usadas.
