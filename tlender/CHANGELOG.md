# CHANGELOG — Tlender

Escrito a partir do PROGRESSO.md, por área.

## Em desenvolvimento (depois da 0.37)

## 0.37 (21/11/2026) — PC 0.37 e Tlender Mobile 0.19 (onda "retarget universal")
- **Retarget universal** (3 subchats): o analisador (`charmap_analyze.c`) reconhece Auto-Rig Pro, Rigify (o novo, o legado e o FBX), Mixamo, MetaHuman, o Mannequin da Unreal, Character Creator / iClone / AccuRIG, Daz Genesis 8 e 9, VRoid / VRM, HumanIK do Maya e os nomes do Humanoid da Unity e rigs próprios de estúdio (membros numerados, pt/es, acessórios fora); IK e FK de mãos e pés por membro, rig só com IK, troca de espaço não é chave (`pose_rigout.c`); aba Configurar rig no perfil `.tlrtp`; rosto modular (expressões próprias, muitos para muitos, português, painel de sliders pelos drivers). Medido nos personagens da série do usuário: 4 membros pelo IK, 0,0 mm; rosto 25 expressões, todas mexem. Ferramenta `tlender_tests rig-inspect <arquivo>`.
- **Física dos ossos**: o rig prende a pose da física (`rig_pin_*`) e recalcula quem depende dela no mesmo quadro (a malha segue ao tocar); Modo Pose parado mostra a Animated; bake na ação da timeline com cópia para o Desfazer bake.
- **Vídeos**: só os à vista decodificam com o play (`imagelib_tick`); "Ver o vídeo no Image Editor" na aba Mocap.

## 0.36 (20/11/2026) — PC 0.36 e Tlender Mobile 0.18 (correção)
- **Correção**: a 0.35 fechava ao abrir com um editor Retarget na interface salva sem armature num lado (`side_buttons`, "Limpar mapa"; relatório #155).
- **Abertura segura**: a marca `abrindo.marca` na pasta das preferências; achada na abertura, a anterior fechou ao abrir: abas de fábrica só na memória e procura de atualização sem o limite de 1 hora.

## 0.35 (20/11/2026) — PC 0.35 e Tlender Mobile 0.17

### Correções
- **Interface salva como no Blender** (PC e Mobile): mudar abas/áreas não grava mais sozinho no userpref.ini; Salvar preferências guarda a interface e ela volta ao abrir e em Arquivo > Novo (`app_ui_restore_saved`, `App.layout_unsaved`).
- **Aba Mocap** (PC): Arquivo > Novo e Abrir zeram a aba; a lista de vídeos é de cada .tlend (antes um arquivo só, que voltava em tudo); lixeira visível em cada vídeo, botão direito e "Limpar a lista". Smoke `rgnovo`.

### Novidades
- **Retarget**: "Limpar mapa" em cada lado (todos os papéis sem osso, Ctrl+Z) e "Limpar tudo" no rosto (com "Desfazer limpeza"). Smoke `rgrosto` confere os dois.
- **Retarget**: o IK do personagem desligado por padrão em qualquer rig (`rtjob_set_target`: `rig_to_fk = true`); a opção "Usar o IK do rig" liga de volta (substitui "Passar o rig para FK"). Woman/Foxy: braços 0,0°, pernas ~10° (igual ao Rigify/auto-rig em `rg-ik ... fk`).

## 0.34 (20/11/2026) — PC 0.34 e Tlender Mobile 0.16 (plano RG)

### Novidades (depois das betas 0.32_b e 0.33_b)
- **Aba Mocap**: vários vídeos (pessoa nova ou outro ângulo, fusão das câmeras: 7,1 cm no mundo contra 9 cm de uma câmera), girar o vídeo, barra com o tempo restante, prévia em tempo real, boneco 3D, root motion ligado/no lugar (também no Exportar); o MAMMA medido e deixado como opção.
- **Retarget**: editor `ED_RETARGET` (menu de editores, Window > Retarget...), rosto em shape keys e ossos/controles com mapa por expressão, perfis salvos por rig, rigs do usuário corrigidos (Delight, Foxy, Woman), perna em IK com polo, rigs que esticam passam para FK sozinhos.
- **Atualizador** pelo relay da Cloudflare (`/releases`, token e cache de 5 min); consulta no máximo 1 vez por hora ao abrir.
- **Correção**: a lista da janela Episódio fechava o programa (#154).

### Plano RG (20/11/2026): mocap refeito sobre o RGB MoCap, importar o FBX dele e retarget intuitivo
- **Motor de mocap**: o código do RGB MoCap (MIT) dentro do Tlender (`mocap_engine/`), rodando com os runtimes e modelos da instalação do usuário (pasta do motor por junções); Preferências > IA > Mocap com gestor de modelos e "Instalar motor".
- **Aba Mocap nova (PC)**: o fluxo do RGB MoCap (ExMR/FlowHMR/GVHMR, achar pessoas e várias pessoas, correção de contatos com edição na linha do tempo, rosto em shape keys, exportar FBX/BVH, prévia da câmera); "Ajustar à imagem" ligado: 135 → 90 mm no mundo contra duas câmeras. O resultado vira a armature do FBX dele na cena (0,0025 mm de diferença).
- **Importar o FBX do RGB MoCap**: esqueleto reconhecido com o mapa de personagem pronto; rosto ARKit/Live Link para shape keys.
- **Retarget**: a conta do RGB MoCap como padrão (14,3 mm do resultado dele, contra 133 mm antes) e a janela Retarget (silhuetas dos papéis, prévia igual ao assado, no lugar, ajuste por osso, lote), PC e Mobile.
- **Removido do PC**: a ponte antiga do FlowHMR e a aba de 6 passos (seguem no Mobile).

## 0.28 (14/11/2026) — PC 0.28 e Tlender Mobile 0.12

### Novidades
- **Kernels da GPU sem espera**: prévia com materiais simplificados no F12 e na vista Renderizada enquanto o kernel da cena compila (F12 no .blend de teste: primeira imagem 34,8 s -> 0,6 s), troca sem tela preta; um `VkPipelineCache` por pipeline (`kernels/<chave>.pc`, chave = SPIR-V especializado + constantes + GPU + driver; 118 MB no lugar de 296 MB; limpeza a partir de 1,5 GB); segunda abertura 2,4 s -> 0,3 s; atualização recompila só o que mudou; aquecimento em segundo plano depois do kernel da cena; Tempo real só com os grupos de node da cena (F12 128 s -> 56 s).

### Correções
- Barra "Compilando os kernels da GPU" parada: agora pelo tempo real, com o que falta.
- Build: dependências de `.h` no Ninja também num worktree configurado sem console.

### Removido
- Portais não euclidianos (da 0.27): arquivos com portal abrem sem ele, com aviso; o kernel voltou ao layout de antes.

## 0.27 (14/11/2026) — PC 0.27 e Tlender Mobile 0.11

### Novidades
- **Motor de shading**: BSDFs Toon, Metálico (F82 Tint e condutor físico n+ik) e Refração; Vidro com anisotropia e película fina; dispersão no Principled (Abbe); Camada de shader (layer do MaterialX, forno branco <= 1); nos três renderizadores, sem custo para quem não usa (bench-heavy +1%, ruído). `.blend` 4.0–5.1 com os três nodes (no 4.0/4.2 o Metálico sai como Principled metálico).
- **Criar materiais**: biblioteca com miniaturas e busca, camadas com máscaras, parâmetros expostos e instâncias de material, texturas soltas no editor viram o node certo, dicas do manual.
- **Várias cenas no arquivo**: Nova, Copiar configurações, Cópia ligada e Cópia inteira; a cena fora de vista não avalia nem ocupa a GPU; View Layers por cena; cena dentro de cena (sobreposição tipo UI, shadow catcher, instância).
- **Portais não euclidianos**: um par de superfícies de qualquer forma entre duas cenas; a vista através do portal no Ray Tracing, no Render X e no Tempo real; objetos cortados no plano enquanto cruzam e a câmera da vista passando de uma cena para a outra sem salto (a física de quem passa ainda não segue simulando).
- **MCP para IA**: servidor nas Preferências > IA (desligado por padrão, localhost, token, só ler ou ler e editar, registro e desfazer) e uma referência da API gerada do código para a IA consultar.
- `.tlend` **v97** (cenas, cenas incorporadas, portais e instâncias de material, em linhas opcionais).

### Correções
- Build rápida: o cache de C vale só dentro da mesma pasta (o compartilhamento entre worktrees trazia caminhos e dependências de `.h` de outra pasta).

## 0.26 (14/11/2026) — PC 0.26 e Tlender Mobile 0.10

### Novidades
- **Path tracers** (Ray Tracing e Render X): árvore de luzes a partir de 8 luzes (257 luzes: ruído 4,5× menor com 64 amostras, +10% de tempo); blue noise feito mas desligado por padrão (viés de ~0,2% no volume de luz, causa não achada; `TLENDER_BLUE_NOISE=1`); amostragem adaptativa no Ray Tracing (medida sem ganho até 1024 amostras: desligada por padrão).
- **Tempo real**: guias de distância para o DLSS Ray Reconstruction e a luz direta do MegaLights pelo filtro do motor; olho de vidro seguindo o raio como o Ray Tracing; emissão procedural nos reflexos e refrações.
- **Pelagem do .blend**: sistemas Hair não editados com os filhos do Blender, Subdivision antes das partículas, UV da superfície nos fios, drivers do Visível/Render do pelo na ida e volta; no Tempo real a amostra de fios espalhada pelo sistema inteiro.
- **Interface**: categorias das barras em colunas arrastáveis (padrão 3), atalhos do Shift/Ctrl/Alt na barra de status, Organizar nodes em todos os editores (Shift+O, Ctrl+Shift+O, alinhar, distribuir, encostar).
- **Uso anônimo**: janela de permissão na primeira abertura, UUID local, ping ao abrir e a cada 5 min (país e estado; sem IP), Worker `/ping` e `/stats` no D1; aba Usuários no Reporter.
- **Build rápida**: `tools/build.ps1` (Ninja + sccache + cache dos shaders pesados, `tl_common`, `/Z7`): pasta nova de ~1 h para ~1 min.

### Correções
- Vista Renderizada borrada sem DLSS (preferência Tamanho do pixel em 8: volta a Automático, que renderiza cada pixel no Windows; opções explicadas e aviso na vista).
- Pontos brancos no Tempo real com DLSS/TSR (histórico do MegaLights 20× → 4×; DLSS RR andando: 1937 → 50 pixels quentes por quadro).
- Íris preta atrás de vidro no Tempo real; cache de luz indireta não determinístico sob carga.
- Atualizador: mostra o tamanho do que baixa de fato, não o do pacote inteiro.
- Perfil Maya: alinhar nodes em coluna em Ctrl+Shift+Alt+V (o Shift+Alt+V é o primeiro quadro).


## 0.25 (13/11/2026) — PC 0.25 e Tlender Mobile 0.09

### Novidades
- **Modelagem revista**: uma barra só no Modo Edição, por categorias (Extrudar e criar, Cortar, Arestas e bordas, Deformar, Limpar e juntar), grupo Modelagem no Modo Objeto em todas as abas, dicas com "como usar", dica por etapa na barra de status, número digitado no HUD e pizza de modelagem (Shift+Q). Ferramentas novas do mercado: Multi-Cut, Connect, Smart Extrude, Fechar furo, Costurar bordas, Solda no alvo, Press Pull, Mudar bevel (chanfro ↔ filete, Quad Chamfer), Desfazer bevel, falloff linear com Twist e Taper, centro da ação pelo clique.
- **Animação revista**: barras por etapa (Bloquear, Spline, Polir), ferramentas de personagem visíveis, dicas ricas, HUD dos sliders e pizza do animador (Alt+K). Novo: troca de espaço sem pulo, espaço temporário, copiar/colar no mundo, travar no mundo (sticky), grupos de keys, smart bake, desenho 2D por quadro, editor de fantasmas, rastreador de arcos, gráfico de espaçamento e ajuda de física (centro de massa, parábola dos saltos).
- **Ícones em dois tons**: modelagem e animação com um desenho próprio por ferramenta, o elemento afetado em laranja.

## 0.24 (13/11/2026) — PC 0.24 e Tlender Mobile 0.08

### Novidades
- **.blend um para um**: drivers iguais ao Blender (dados da Armature, Euler de osso, hide, mute e propriedades das restrições, contexto, Use Self, 16 variáveis, F-modifiers; Shot_01 370/370), hair por partículas fio a fio e Curves curva a curva, exportação de hair, câmeras completas (7 panorâmicas, DOF com osso, Movie Clips, Camera Solver), cortes de câmera de qualquer cena e strips de Cena como shots, propriedades customizadas de todo tipo, todos os mapas UV, atributos, normais customizadas, Edge Split, espaço Custom, textos. `tlender_tests blend-audit` lista item a item o que fica de fora.
- **Texture Graph ao vivo nos materiais**: as Saídas no seletor do Image Texture (`texgraph:<grafo>/<saída>`), animáveis por keys e drivers, em 16 bits (`KIMG_FORMAT_RGBA16`, PNG 16 lido com os 16 bits), avaliadas na GPU (4096 animado a 60 FPS) ou em segundo plano na CPU, tamanho na viewport, Bake estático ou animado em loop.
- **"#expr" em todo campo animável** cria um driver (antes só nos de transformação).


## 0.23 (12/11/2026) — PC 0.23 e Tlender Mobile 0.07

### Novidades
- **Cortes de câmera como no Blender**: Ctrl+B na linha do tempo (e no Dope Sheet, Graph Editor e NLA) liga a câmera ativa ao marcador do quadro atual; a cena troca de câmera nos marcadores ao tocar, ao arrastar a agulha, na vista da câmera e no render. Menu Marcador novo; os cortes vão e voltam no .blend.
- **Tudo animável**: qualquer campo com valor (caixas de marcar, listas, cores, entradas dos nodes dos materiais e do Mundo, modificadores, câmera, luz, render) recebe keyframe (I, Alt+I, Shift+Alt+I) e driver (Ctrl+D, menu do botão direito, Copiar caminho de dados), com as cores do Blender (amarelo, verde, laranja, roxo); as curvas aparecem no Dope Sheet e no Graph Editor e vão e voltam pelo .blend com os caminhos de dados do Blender.
- Modelagem e lookdev: modificador só na seleção e instanciado, Smart Bevel pós-booleano, camadas de escultura, Polypaint e Selection Sets, aba Lookdev, rugas pela tensão da malha, áudio dirigindo a animação, After Effects e OpenTimelineIO.
- Arquivos: .blend do Blender 2.7x, links soltos e overrides sem pai, cancelar importação com barra de progresso, arquivos dourados Blender <-> Tlender, .blend pesados mais rápidos e strips de meta e de cena.
- Flipbooks de gases para jogos (EXR com vetores de movimento e six-way), Grafo de texturas no estilo Designer e transferência de texturas entre UVs com predefinições por engine.
- Geometry Nodes: node Wrangle (expressão por elemento), 24 nodes novos com as zonas de repetição e de simulação, e a ida e volta das árvores no .blend.
- **Pose por arrasto em rigs de qualquer origem**: Sistemas de rig reconhecidos pelo Tlender (Auto-Rig Pro, Rigify, AdvancedSkeleton, Mixamo/HumanIK, Unreal/MetaHuman, VRoid, Character Creator, Daz, Biped, CAT, SMPL, Valve, MakeHuman); o arrasto posa pelos controles do rig e segue os membros em IK pela alça de IK; rig não reconhecido é definido em 7 cliques (Definir passo a passo).
- **Exportar para a Rivora Engine (.rasset)** (Arquivo > Exportar > Exportadores especiais): malhas, materiais com as imagens, esqueletos com a pele, animação de objetos e ossos, luzes e câmeras num arquivo só, no formato de troca com a Rivora Engine (A9).
- Geometry Nodes: árvore GEOMETRY e modificador, geometria com atributos por domínio, Planilha (Spreadsheet) com prévia
  por node, e campos com avaliação preguiçosa (na CPU).
- Simulação: whitewater na GPU (spray, espuma, bolhas) com shader de espuma, oceano FFT com rastro de barco e tanque
  FLIP, e receitas de VFX de um clique (Adicionar > Simulação > Receitas de VFX).
- Modo Maya: ícones por perfil com um pacote estilo Maya desenhado do zero, Attribute Editor, Hotbox (segurar Espaço) e
  aba de materiais estilo Hypershade com atribuir pelo marking menu.
- USD em camadas (a cena ligada ao estágio, edições gravadas como camada sem achatar) e MaterialX; OpenPBR como material de
  troca; Alembic e USD mais completos (atributos, cores, várias UVs, shape keys, instâncias) e para os caches das
  simulações; NanoVDB exportado e OpenVDB 13 conferido.
- Captura ao vivo (Janela > Captura ao vivo): rosto (52 formas do ARKit) e corpo pelo protocolo VMC, o personagem e o
  rosto seguindo ao vivo, e o take gravado vira keys comuns numa camada nova.
- Modo Maya: pivô de rotação e de escala separados da origem (Centralizar, Assar e Zerar pivô, Afetar só os pivôs) e
  histórico de construção (primitiva com parâmetros e operações do Modo Edição como nós; janela Nós do histórico).
- Pose e movimento, etapa 2 (com as ferramentas de pose ligadas): classe do rig e Check Rig, tela de correspondência estilo HumanIK,
  Retarget por papéis e cadeias, BVH com JSON lateral, biblioteca de esqueletos de origem, Motion Check, travas no tempo e Alcance,
  trilha editável com pincel de suavizar e zoetrópio.
- Texto 3D (Adicionar > Curva > Texto 3D) com a fonte do sistema, profundidade e chanfro; Loft pelas curvas selecionadas; modificador
  Spline Wrap (dobra o objeto ao longo de uma curva).
- Motion blur das simulações (Render > Desfoque de movimento > Simulações e instâncias): volumes, partículas, hair e instâncias borram.
- Fumaça e fogo: Perturbação e Retalhamento (frente turbulenta), look pós-simulação sem simular de novo, fogo como fonte de luz no Tempo real
  e volume toon, rastros mágicos e luz divina.
- Referências com namespaces: o mesmo arquivo pode ser ligado mais de uma vez (dois do mesmo personagem), cada referência com o prefixo
  dela nos nomes e as edições dela preservadas ao recarregar (Arquivo > Ligar > Namespace).
- Painel do episódio (Janela > Episódio...): as cenas de um episódio da série com estado, prévia, versão da animação e playblast, lidas
  das pastas só para leitura; notas por cena guardadas nas configurações do programa.
- Takes (Saída > Takes): variações da mesma cena (câmera, materiais, visibilidade no render, amostras); a fila renderiza cada take na
  pasta dele (--takes, --take) e um shot pode escolher o take dele.
- Shots (Saída > Shots): o corte do episódio por câmera; fila de render dos shots em outro processo, que continua de onde parou, com
  acumulação de sub-quadros (motion blur) e vídeo final; os shots renderizados viram faixas no Sequenciador. Linha de comando:
  --shots, --accum, --video.
- Pose por arrasto (com as ferramentas de pose ligadas em Preferências > Animação): alças no corpo, pinos, pés no chão, espelho ao vivo,
  limites e equilíbrio, sobre um solver de corpo inteiro; a pose sai nos controles do rig (FK, IK e polo do auto-rig) e pelo seletor de personagem;
  botões na barra de ferramentas, na Shelf e no Channel Box do modo Maya.
- Lip sync automático em português (Dados > Lip sync): o som da fala e o texto do roteiro viram keys comuns nas shape keys da boca
  (visemas viseme_*, shapes ARKit ou chaves criadas para você modelar).
- Corretivas por pose (Dados > Corretivas por pose): esculpir numa cópia da malha na pose e aplicar como shape key que dá a forma
  esculpida nessa pose; Interpolador de pose (RBF) liga cada corretiva só na pose dela, com passagem suave.
- Camadas de pesos (Dados > Camadas de pesos): pesos em camadas com opacidade e máscara, o pincel e o menu Pesos agem na camada ativa;
  travar grupo de vértices; copiar e colar os pesos de um vértice; transferir pesos de outra malha; Voxel bind (pesos pelos ossos
  medidos por dentro da malha, sem vazar de uma perna para a outra), também em Definir pai > Com voxel bind.
- Colisores por SDF na GPU (opção da cena, desligada por padrão): o personagem animado colide com fumaça, líquido e hair sem a malha
  deformada passar pela CPU.
- Simulação dirigida na fumaça: forma-alvo (a fumaça forma uma letra), segurar o quadro e pincel de velocidade (o traço vira força com keys).
- Tecido: rasgar e cortar pela curva e molas internas.
- Multidão: node "Fugir do perigo" (fogo e água) e as predefinições "Multidão foge do fogo" e "Multidão foge da onda".
- Cache de reprodução: os rigs de cada quadro ficam guardados (só as matrizes dos ossos); tocar de novo não recalcula IK nem
  constraints, a linha de tempo é calculada sozinha com o programa parado (linha verde na régua) e mudar uma key só refaz o
  trecho que ela alcança. Preferências > Animação > Cache de reprodução.
- Rolling shutter da filmagem no render: a importação do RealScan traz o tempo de leitura do sensor e o render lê cada
  linha no instante dela, sem borrar; o 3D encaixa na filmagem a menos de 0,1 px (antes 0,4 a 0,5 px).
- Passe de volume: Saída > Passe de volume guarda à parte o que a fumaça, o fogo e a névoa mostram, na saída Volume do
  node Camadas de render e no EXR multicamada, para mudar a cor ou a força do efeito na composição sem renderizar de novo.
- Pose e movimento (primeira parte, desligada por padrão em Preferências > Animação): Definição de personagem (papéis dos ossos)
  com analisador automático, pose de referência (T/A pose) e limites por junta com centro de massa.
- Vistas ACES 1.3 e ACES 2.0 na Gestão de cor, iguais às do Blender 5.
- Deep EXR: Saída > Deep EXR grava ao lado de cada EXR um arquivo com as amostras de profundidade de cada pixel, para
  juntar renders por profundidade na composição.
- Cryptomatte: passes de ID por objeto, material e asset no EXR multicamada (Saída > Cryptomatte), no formato que o
  Blender e o Nuke leem, e o node Cryptomatte no Compositor, com lista de nomes e conta-gotas no fundo do editor.
- Deformadores de estúdio na pilha de modificadores: Nonlinear (curvar, torcer, afunilar, esmagar e esticar, senoide, onda),
  Cluster, Soft Mod, Delta Mush, Wire e Proximity Wrap.
- Cache único das simulações em disco (`.tlsim`) para tecido, corpo macio e corda: o bake roda em segundo plano, continua de
  onde parou se for interrompido e a cena reabre sem simular de novo; limite de memória em Preferências.
- Fila de bakes e `tlender --bake`: bakes das simulações pela linha de comando, sem janela, retomáveis.
- Película fina (Thin Film) do Principled BSDF: a espessura e o IOR da película agora dão as cores de interferência
  (bolha de sabão, óleo, verniz) no Render X, no path tracer e no Tempo real, iguais às do Cycles.
- **Perfis de interface**: o Tlender pode ficar com as teclas, o mouse, os nomes, os menus e os painéis de outro
  programa (Blender, Maya, Unreal Engine, Cinema 4D, Houdini, Source Filmmaker), trocando no seletor do alto da janela
  sem mexer na cena. Os perfis são arquivos de dados; o perfil Blender é o Tlender de sempre.
- **Configuração rápida** na primeira abertura e em Ajuda: "De qual programa você vem?", com um tour de cinco passos.
- **Perfil Maya**: Status Line, Shelf com abas (e a aba Custom, que recebe comandos arrastados da busca), Tool Box,
  Channel Box com Layer Editor, Time Slider e Range Slider, linha de comando com histórico, linha de ajuda, Outliner sem
  coleções, conjuntos de menus (F2 a F6), marking menus no botão direito (com gesto rápido), nomes do Maya nos objetos
  novos, F9 / F10 / F11 para vértice, aresta e face, teclas seguradas de encaixe, S e Shift+W / E / R para keyframes.
- **Busca de comandos** pelo nome de outros programas ("Freeze Transformations" acha Aplicar transformação), e
  **"Onde fica?"**: Ctrl + Enter num resultado abre o menu do comando com o item piscando.
- **Objeto**: Aplicar transformação, Definir origem, Agrupar e Desagrupar, Excluir histórico (aplica os modificadores
  preservando shape keys), afetar só as origens, selecionar aleatório e espelhado, seleção por caixa (B) e por laço.
- **Vista**: desfazer e refazer da vista, Repetir o último comando, máscaras de seleção por tipo de objeto.
- **Arquivo**: Salvar incremental.
- **Keyframe por canal** no Channel Box (um canal de cada vez) e Auto Key só nos canais já animados (perfil Maya).
- **Folha de atalhos para imprimir** (PDF A4 do perfil em uso) e **registro de teste** local e opcional, em Ajuda.
- **Avaliação da cena**: as malhas de personagens diferentes são deformadas ao mesmo tempo (uma por thread), com o
  mesmo resultado de antes; 3 personagens ficaram 4,7 vezes mais rápidos na deformação em CPU numa máquina de 16
  threads. Novo painel **Profiler da cena** (dados da Armature): custo por objeto e por etapa da avaliação.
- **Scripts em Python**: com um Python 3.10 ou mais novo instalado, o Tlender roda scripts que chamam os comandos do
  programa, leem e alteram os dados da cena, reagem a abrir, salvar e mudar de quadro, e criam itens de menu e
  painéis próprios (`import tlender`). Um script com erro não derruba o programa. Sem Python, nada muda.
- **Editor de texto e Console Python**: dois editores novos para escrever e rodar scripts (cores de sintaxe, números de
  linha, completar, Executar com Alt+P) e para testar uma linha de Python por vez vendo o resultado.
- **Histórico do desfazer** (menu Editar): a lista dos passos; um clique volta direto a qualquer um.
- **Recuperação**: a tela de abertura diz a data e a hora do autossalvamento, e depois de um travamento o aviso
  oferece recuperar a cena salva na hora ou o autossalvamento, o mais recente primeiro.
- **Abrir de novo uma cena com nodes**: o kernel de render da cena é pedido assim que o arquivo abre, pelo que os
  materiais dela são, sem esperar a cena ser convertida.
- **Tempo real**: o primeiro F12 de uma cena pesada ficou 60 % mais rápido (de 5,8 s para 2,3 s numa cena de 6,7
  milhões de triângulos): a preparação da cena começa quando o arquivo abre, em segundo plano.
- **Linha de comando**: `tlender.exe --render cena.tlend` renderiza sem abrir a janela (um quadro, um intervalo ou a
  animação), `--queue fila.txt` roda vários trabalhos e continua de onde parou se for interrompida, e `--export`
  exporta a cena.
- **Preservar volume por vértice**: no modificador Armature, "Mistura por grupo" deixa um grupo de vértices dizer onde
  usar dual quaternions (ombros, antebraços torcidos) e onde ficar com a deformação comum.
- **Conjuntos de canais** (Channel Sets): grupos nomeados de canais, de controles ou de um personagem inteiro, que
  filtram o Dope Sheet e o Editor de gráficos (menu Conjunto nos dois).
- **Editor de gráficos**: tangente Plateau, filtro Butterworth, Reamostrar, curva fantasma (a curva de antes fica
  desenhada enquanto se edita) e Stepped Preview também no menu Exibir.
- **Fantasma da malha e caminho de movimento editável**: o onion skin pode mostrar a malha deformada dos quadros
  vizinhos, e arrastar um ponto do caminho de movimento muda a key daquele quadro.
- **Modificadores Decimate, Remesh, Shrinkwrap e Lattice**, com o objeto Lattice, salvos no `.tlend` e exportados para o
  `.blend`.
- **Menus Pesos e Curvas** no cabeçalho da vista (Pintura de pesos e Sculpt de curvas), e **Live Unwrap** no editor UV:
  mover um pino refaz o unwrap das ilhas na hora.
- **Editor NLA**: faixas e strips de ações por objeto, abaixo das camadas de animação; as strips de um `.blend` agora são
  importadas em vez de descartadas. Nos clipes: casar um osso entre dois clipes (o pé não salta), Time Warp e áudio.
- Aplicar e Definir origem também em curvas; seleção por laço com Ctrl + botão direito.

### Correções
- **Pose por arrasto natural no Auto-Rig Pro e nos outros rigs** (vídeo de 12/11 às 14:23): a perna e o braço giram no quadril e no ombro (não no meio da coxa), o pé plantado deixa o calcanhar subir, o quadril arrastado agacha sem girar o corpo, e uma solução que saltaria é refeita a partir da anterior; sem mais torções irreais nem joelho virando.
- **A faixa "Digitando:" do celular não aparece mais no PC** ao escrever num campo: no Windows ela só vem com a barra de toque ligada (mesas digitalizadoras e monitores de toque faziam o Windows se dizer tela de toque).
- **Pose por arrasto sem torções e mais leve** (vídeo de 12/11): arrastar um pé ou uma mão não gira mais o corpo inteiro (opção Tronco firme), o joelho não vira de lado e não há mais o quadro em que o modelo inteiro "bugava"; no Auto-Rig Pro cada atualização caiu de 33-46 ms para 15-20 ms.
- Arrastar o mouse por várias caixas de seleção (ligar todas de uma vez) não fecha mais o programa (assert do ImGui; relatório issue 125).
- O Editor de texto não fecha mais quando o texto fica sem buffer depois de Executar script (issue 126).
- O teste interno de perfis não corrompe mais a memória (um resumo do hash da vista sem inicializar; issues 127 e 128, builds de teste).
- Desfazer agora volta shape keys (valor, chave criada ou removida): o passo de desfazer da malha não as guardava.
- Texturização: uma camada ou gerador refeito não mostra mais, de vez em quando, o resultado antigo (o cache confundia o
  plano novo com o que tinha acabado de ser liberado).
- Compositor: com Compositing ligado e filme transparente a imagem não sai mais opaca; o alfa chega à janela de
  render e aos arquivos PNG/EXR, igual ao render sem compositor.
- Tempo real: o Light Linking e o Shadow Linking no Tempo real agora valem como no Render X e no path tracer (antes a luz
  iluminava e fazia sombra em tudo); luz com a sombra desligada também deixa de fazer sombra.
- Vídeo como fundo da câmera e em empties de imagem: o quadro mostrado é o mesmo da timeline, em play e em scrub. Vídeos
  de celular (taxa variável, com quadros perdidos na gravação) não ficam mais 1 quadro fora da câmera rastreada.
- Vídeo pesado (decodificação mais lenta que a timeline) não segura mais a interface: fica o último quadro pronto e a
  barra de status avisa.
- Hair por densidade numa malha com um vértice muito longe (arquivo danificado) não gera mais 50 milhões de raízes: o
  total é limitado e o painel do hair avisa.

- Abrir um AVI com listas aninhadas lia fora da memória do leitor.
- Partículas com colisão entre si, hair e fumaça na GPU: três usos incorretos do Vulkan (podiam falhar em outros
  drivers).

### Estabilidade
- **Crash ao apagar o meta-rig depois de gerar o rig** (issue 132): o painel de Retarget do rig recém-gerado, ainda sem mapa de personagem, travava o programa.
- O pacote leva as licenças das bibliotecas usadas (Dear ImGui, cimgui, GLFW, zstd, Open Image Denoise e oneTBB) na pasta `licenses`.
- Testes de tempo do Tempo real (64 × 4 luzes, custo da névoa) medidos por mediana de rodadas.
- Suíte rodada com ASan e com a validação Vulkan.

### Betas por fase (só Windows, em `tlender\betas\`, sem verificação extra)
- **0.23_b** (`tlender\betas\Tlender-beta-rigs2-2026-11-12`, local, commit `82463ca8`): a anterior mais a pose por arrasto sem torções e mais leve (vídeo de 12/11).
- **0.23_b** (`tlenderetas\Tlender-beta-rigs-2026-11-12`, local, commit `450a66b1`): a da F2 mais a pose por arrasto em rigs de qualquer origem (Auto-Rig Pro e os outros sistemas, guia de 7 ossos) e o exportador para a Rivora Engine (A9).
- **0.23_b** (`tlender\betas\Tlender-beta-F2-2026-11-12`, local): fim da F2 (MVP do núcleo): pose por arrasto, mapeador e retarget, captura ao vivo, lip sync, takes, sequencer de cinema, texto 3D, simulação da série (whitewater, oceano, receitas), modo Maya (pivôs, histórico, ícones, Attribute Editor, Hotbox, Hypershade) e o começo da F4 (USD, Geometry Nodes).
- **Tlender-beta-F1-2026-11-12** (versão 0.23_b, commit `6d03886e`; pasta e `.zip`): fase F1, a base de estúdio. Avaliação da
  cena em paralelo com profiler, Python embutido com Editor de texto e Console, histórico do desfazer e recuperação,
  painel de saúde com as cenas de VFX, cache de kernels por cena, F12 do Tempo real mais rápido, linha de comando
  (`--render`, `--queue`, `--export`, `--bake`), dual quaternion, Channel Sets, Graph Editor de estúdio, fantasma da
  malha, cache único das simulações (`.tlsim`) e fila de bakes. Junto vieram itens já feitos da F2 (modelagem,
  deformadores, NLA, Light Linking no Tempo real, thin film, alfa no compositor).
- **Tlender-beta-F0M-2026-11-11** (versão 0.23_b, commit `b1a83d1`; pasta e `.zip`, com o roteiro da rodada 1 de teste
  na pasta): fase F0M, o modo Maya mínimo. Perfis de interface como dados, os painéis e as teclas do Maya, busca pelo
  nome de outros programas, Configuração rápida, folha de atalhos e registro de teste (lista em Novidades).
- **Tlender-beta-F0-2026-11-11** (versão 0.23_b, commit `3b6733d`; pasta e `.zip`): fase F0, arrumar a casa. Vídeo de
  referência em sincronia com a timeline (taxa variável, espera de no máximo 1 quadro com aviso), teto das raízes do
  hair por densidade, testes de tempo por mediana, correções achadas pelo ASan e pela validação Vulkan (leitor de AVI,
  hair, fumaça e partículas na GPU), notas-dev com o estado real.
