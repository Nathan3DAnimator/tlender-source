# Tlender 0.08
@date 2026-10-29
@summary Tempo real com Nanite, céu e chuva, tracking e rotoscopia, aba Rigging, aba Simulation, temas, atualização automática e muito mais.

Estas são as notas da versão 0.08. Cada item diz o que mudou e, nas otimizações, os números de antes e de agora.

## Tempo real: Nanite, F12 rápido e modos de visualização {#realtime}
@kind novo
O motor Tempo real ganhou níveis de detalhe por clusters, como o Nanite: malhas pesadas e personagens com ossos
desenham menos triângulos longe da câmera, sem costuras. O F12 reaproveita a cena que a viewport já tem pronta, e a
resolução do render final pode ficar abaixo de 100% com o TSR completando o resto.
- Modos de visualização como os da Unreal: Clusters, Triângulos, Níveis de detalhe, Só iluminação, Cache de radiância,
  Complexidade das luzes, MegaLights, Texturas virtuais e outros, no popover do sombreamento.
- DLSS e TSR na viewport e no F12.

| Cena pesada (6,75 M triângulos) | Antes | Agora |
|---|---|---|
| Triângulos desenhados | 3,94 M tri | 1,42 M tri |
| F12 de 64 quadros | 66,6 s | 9,1 s |

## Névoa volumétrica, luzes volumétricas, DOF e motion blur no Tempo real {#volumetrics}
@kind novo
Uma névoa de altura como a da Unreal, com densidade, cor, ruído e vento, nos três motores. Cada luz pode ter o próprio
feixe volumétrico (como as luzes visíveis do Cinema 4D), na névoa ou sozinha. O Tempo real passou a mostrar volumes,
fumaça e fogo, profundidade de campo e desfoque de movimento, na viewport e no F12.
- Aba Mundo > Névoa volumétrica; propriedades da luz > Luz volumétrica.

## Céu e chuva {#sky-rain}
@kind novo
Um céu completo com atmosfera, sol, lua, estrelas e nuvens volumétricas, com a hora do dia, as estações e o vento, e
13 predefinições (amanhecer, pôr do sol, noite estrelada, tempestade...). A chuva reage à cena: molha só o que está
exposto (embaixo de um telhado fica seco), junta poças onde a água realmente para, escorre e forma goteiras nas
beiradas dos telhados, com respingos e ondulações nas poças.
- Aba Mundo > Céu e Chuva; Adicionar > Simulação > Céu e Clima.
- Nodes novos: Céu, Textura de céu, Informações da chuva, Superfície molhada e Ondulações da chuva.

## Motion tracking e reconstrução da cena {#tracking}
@kind novo
Uma aba Motion Tracking com o Editor de clipe: rastreia o vídeo, resolve a câmera (também com a lente desconhecida),
monta a cena 3D com a câmera animada, reconstrói uma malha do ambiente, estima o sol e o céu do vídeo e monta a
composição para o 3D se misturar com o vídeo, com sombra, grão e desfoque iguais aos do vídeo.
- O botão Tudo automático faz tudo isso de uma vez.
- Camadas de render: renderize só os personagens, só a sombra (shadow catcher) ou a oclusão.

## Rotoscopia {#rotoscoping}
@kind novo
Uma aba Rotoscoping com máscaras por splines (Bézier e B-spline, pluma por ponto, keys por forma e por ponto, motion
blur), rastreio planar como o do Mocha (para quando algo passa na frente) e uma rotoscopia automática: uma caixa ou
alguns cliques no objeto e ele é recortado e seguido pelo vídeo. Com o SAM 2.1 instalado, a automática usa o modelo da
Meta na GPU.
- O node Máscara leva a máscara para o compositor; exporte em PNG ou EXR.

## Animation Timeline e playblast {#animation}
@kind novo
Uma linha do tempo dedicada aos animadores, com as ferramentas do AnimBot: sliders de tween, ease e empurrar, mover
keys, intervalos, stagger, overlap, redutor de keys, smart key, keys em 2s, cores das keys, locators e marcadores por
personagem. A biblioteca de poses mostra miniaturas quadradas pela câmera. O playblast grava a vista em vídeo ou
imagens, sem overlays.

| Playblast de 240 quadros em 1080p | Antes | Agora |
|---|---|---|
| Vídeo H.264 | 100 s | 6 s |

## Aba Rigging, painel de rig e rig facial {#rigging}
@kind novo
Uma aba Rigging. O Painel de rig mostra as coleções de ossos em linhas que você organiza, com a troca IK/FK embaixo.
O auto-rig ganhou módulos de rosto (mandíbula, lábios com zíper, pálpebras que piscam na esfera do olho, sobrancelhas,
bochechas, nariz, língua), colocação por marcadores clicados na malha, pesos do rosto e as 52 shape keys do ARKit.
- Editor novo Controles faciais, com joysticks e sliders.

## Física dos ossos, músculos e gordura {#rig-physics}
@kind novo
Ossos que balançam e colidem com outros ossos e com a malha (uma capa que bate no corpo, ignorando a parte da malha que
o próprio osso move), estáveis mesmo em casos extremos. O modificador Muscles & Fat incha músculos ao flexionar e faz a
gordura balançar, com predefinições.

| 512 ossos dinâmicos colidindo | Antes | Agora |
|---|---|---|
| Por quadro | 389 ms | 47 ms |

## Aba Simulation com nodes {#simulation}
@kind novo
Uma aba Simulation como o EmberGen e o LiquiGen: monte gases, líquidos, terreno e partículas com nodes (formas,
emissores, forças, colisores, combustão, whitewater) e eles criam e mantêm os objetos da simulação. 50 templates
prontos. O material do gás e do líquido é editado no Editor de shader.

## Simulações mais rápidas em cenas grandes {#sim-performance}
@kind desempenho
Fumaça e líquidos numa casa inteira com vários cômodos, portas e janelas: as paredes viram colisores uma vez só, o
domínio cresce sem realocar a cada passo e o bake grava os arquivos em paralelo com a simulação.

| Casa pegando fogo, 4,8 M células, 250 quadros | Antes | Agora |
|---|---|---|
| Bake em disco | 350 s | 28,7 s |
| Tocar | 13,7 s | 6 s |

## Molhar e queimar; terreno com respingos {#burn-wet}
@kind novo
O modificador Queimar espalha fogo pela malha: carboniza e deixa preto, ou consome como papel até sumir, com a borda
em brasa laranja e branca, e alimenta a fumaça. A Camada molhada põe um material molhado por cima de onde o líquido
passou, secando com o tempo. O terreno deformável não estica mais quando algo sobe e espirra terra quando algo cai.

## Texturing como o Substance Painter {#texturing}
@kind melhoria
Arraste um material da prateleira para a malha sem sair do modo de pintura, com a região destacada (texture set, ID de
cor, ilha UV ou parte da malha). Os materiais inteligentes funcionam (assam os mapas da malha sozinhos quando faltam).
Importe materiais PBR baixados da internet (imagens, pasta ou .zip, com mapas ORM e ARM).

## Subsurface, Noise 4D e o fogo {#shading}
@kind novo
Subsurface de verdade (random walk, como o Cycles), no Principled e no node Espalhamento subsuperficial, também na aba
Texturing. O Noise Texture ganhou 1D, 2D e 4D e os tipos do Blender. O fogo dos shaders ficou laranja e amarelo, e a
fumaça das chamas tem sombra, luz própria e fumaça do calor ajustáveis.

## Fur animado e hair do Blender {#fur}
@kind desempenho
Personagens com pelagem animam no Tempo real sem converter a cena a cada quadro, e o hair e as partículas de arquivos
.blend (Curves e o sistema antigo) são importados.

| Personagem com 1 M de fios no Tempo real | Antes | Agora |
|---|---|---|
| Atualização por quadro | 7,1 s | 0,3 ms |

## Pipeline: links entre arquivos {#pipeline}
@kind novo
Arquivo > Ligar e Pipeline: cada departamento trabalha no seu arquivo (Modelagem, Textura, Rigging, Animação, FX,
Lighting, Render) ligado aos outros. Quando o modelo muda pouco, UVs, pesos e shape keys são transferidos; a animação
pode usar uma versão leve da malha.

## Vista Sólido: alfa, canais e DOF; formatos de imagem {#viewport-solid}
@kind novo
No Sólido com Textura, o alfa das imagens recorta, e uma caixa mostra só um canal do material (cor base, rugosidade,
metálico, normal...). Pela câmera, a vista mostra a mesma profundidade de campo do render. O Tlender abre todos os
formatos de imagem do Blender: TIFF, OpenEXR (todos os codecs), WebP, JPEG 2000, DDS, PSD, TGA, BMP, Iris, DPX, Cineon,
HDR, e AVIF/HEIF pelo Windows.

## Fluidez: sem travadas e sem esperar kernels {#fluidity}
@kind desempenho
Mudar uma luz, o sol ou um valor de material renderizando não refaz mais a cena: só a parte que mudou vai para a GPU.
Os kernels de todos os motores compilam ao abrir. O Render Animation voltou a funcionar com qualquer motor e formato,
e há um botão ao lado do Renderizar imagem.

| Viewport renderizada, cena de 1,59 M triângulos | Antes | Agora |
|---|---|---|
| Arrastar a intensidade do sol | 4 FPS | 120 FPS |
| Maximizar a vista (pior quadro) | 435 ms | 38 ms |

## Interação: contas, números no G/R/S e cursor contínuo {#interaction}
@kind melhoria
Contas em qualquer campo (1m + 30cm, pi/2 rad); números digitados durante G/R/S (R Z 90); #frame num campo cria um
driver; o mouse dá a volta pela área durante um arraste; Shift+clique seleciona um intervalo no Outliner e arrastar
sobre as caixinhas liga ou desliga várias; a roda dá zoom dentro da vista da câmera sem sair dela.

## Temas e predefinições de interface {#themes}
@kind novo
14 temas (os do Blender e os do Maya, Unreal, Houdini, Cinema 4D, Source Filmmaker...) e predefinições que trocam
tema, atalhos, navegação e abas para ficar parecido com esses programas. Um editor de tema e um modo de edição da
interface para esconder itens e reordenar barras.

## Manual: referência de todos os nodes {#node-manual}
@kind novo
Ajuda > Manual > Nodes: todos os nodes do Editor de shader, do Mundo, do Compositor e do AnimGraph, desenhados como no
editor, com a explicação de cada entrada e saída, uma prévia e um exemplo. F1 sobre um node abre a página dele.

## Tela de abertura e ícone novo {#splash}
@kind novo
Ao abrir, o Tlender mostra uma tela de abertura como a do Blender: a imagem com a versão, Novo arquivo, Abrir e
Recuperar a última sessão à esquerda, os arquivos recentes à direita e os atalhos para as notas, o manual, o bug report
e as sugestões embaixo. Um clique fora dela ou Esc fecha.
- Ajuda > Tela de abertura abre de novo; a caixa "Mostrar ao abrir o Tlender" (e Preferências > Interface) desliga.
- Arquivo > Abrir recente lista os últimos arquivos abertos ou salvos.
- O programa tem um ícone próprio na janela, na barra de tarefas e no Explorer.

![A tela de abertura, com o aviso da versão nova em cima](splash.png)

## Notas da versão {#release-notes}
@kind novo
Ajuda > Notas da versão (abaixo do Manual) mostra o que mudou em cada versão, com imagens e textos. Na primeira vez que
uma versão nova abre, a tela de abertura mostra um aviso em cima dela, com um botão para as notas e outro para fechar.
- Nas otimizações, uma tabela com Antes e Agora mostra também o ganho.
- Clique numa imagem para vê-la no tamanho original.

## Atualização automática {#updater}
@kind novo
Ao abrir, o Tlender procura uma versão nova nas releases do GitHub (nunca as betas). Achou, pergunta: Atualizar, Fechar
ou Nunca avisar. Atualizar baixa o pacote, confere a assinatura do projeto e instala quando o Tlender fecha, abrindo a
versão nova. Ajuda > Procurar atualizações faz a mesma busca na hora.
> Um pacote que não confere com a assinatura nunca é instalado.

## Relatórios e sugestões para os desenvolvedores {#reports}
@kind novo
O bug report e o relatório de crash podem ir direto para o GitHub do projeto, e Ajuda > Enviar sugestão manda uma ideia
com o seu nome. Antes de sair do computador, o texto perde o seu nome de usuário, a pasta pessoal, o nome do computador
e os e-mails; sem internet, ele espera numa fila e vai na próxima vez.

## Estabilidade {#stability}
@kind correcao
Uma revisão geral com testes automáticos que clicam pela interface e abrem arquivos danificados achou e corrigiu crashes
e travamentos: GPU sem memória (terreno, hair, texturização), F3 no Modo Pose, arquivos .blend, .usdc e glTF danificados,
desfazer no meio de um traço de pintura, hair com dinâmica depois de editar o corpo e Conectar caminho de vértices (J)
numa malha grande.
