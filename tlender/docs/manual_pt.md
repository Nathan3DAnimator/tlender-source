# Introdução {#intro}
O Tlender é um editor 3D inspirado no Blender, focado em modelagem básica, rigging, animação e render rápido. Este capítulo mostra a interface, os arquivos e como configurar o programa.

## Bem-vindo ao Tlender {#welcome}
@tags inicio comecar sobre
O Tlender segue as convenções do Blender: o mesmo mapa de teclas, os mesmos padrões (unidades em metros, Z para cima, primitivas do mesmo tamanho) e as mesmas convenções de luz do Cycles. Quem já usa o Blender se sente em casa; quem está começando pode seguir este manual na ordem.
O que dá para fazer:
- Modelar com primitivas, Modo Edição e extrusão, e desembrulhar UVs (manual ou automático).
- Criar materiais com os nodes do Blender e renderizar na GPU ou na CPU, com denoiser.
- Fazer rigging com armatures, pesos automáticos, Pintura de pesos e restrições de osso (IK, copiar, limitar).
- Animar com keyframes, Dope Sheet, Editor de gráficos, camadas de animação no estilo do Maya e um AnimGraph com máquinas de estados.
Começando agora? Siga os [primeiros passos](#start-here).
> Aperte {key:HELP} sobre qualquer editor para abrir a página dele neste manual.
@see manual interface viewport-navigation

## Como usar este manual {#manual}
@tags ajuda documentacao pesquisa busca f1
O manual fica dentro do programa: Ajuda > Manual, ou {key:HELP} com o mouse sobre um editor (abre direto a página daquele editor, e no Viewport 3D a página do modo atual).
- A coluna da esquerda mostra os capítulos e tópicos. Clique num capítulo para ver o resumo dele ou na seta para abrir a lista.
- O campo de pesquisa ({key:DOC_SEARCH}) procura em títulos, textos e atalhos, sem ligar para acentos e maiúsculas. Várias palavras procuram as páginas que têm todas. Clicar num resultado abre a página já no trecho encontrado, destacado em amarelo.
- {key:DOC_BACK} e {key:DOC_FORWARD} (ou os botões de seta e os botões laterais do mouse) voltam e avançam no histórico.
- A- e A+ mudam o tamanho do texto. A barra entre as colunas pode ser arrastada.
- O Manual é um editor como os outros: dá para colocá-lo numa área de qualquer espaço de trabalho (botão de tipo de editor) ou numa janela flutuante.
> Os atalhos citados no manual são os do seu mapa de teclas: se você trocar um atalho nas Preferências, o manual mostra o novo.
@see shortcuts preferences

## A interface {#interface}
@tags janela menus barra superior espacos de trabalho workspace status
No topo fica a barra de menus (Arquivo, Editar, Janela, Renderizar, Ajuda) e as abas dos espaços de trabalho. Os menus da Viewport 3D ficam no cabeçalho dela, ao lado do seletor de modo, e mudam com o modo: Exibir, Selecionar, Adicionar e Objeto no Modo Objeto; Malha, Vértice, Aresta, Face e UV no Modo Edição de uma malha; Armature, Pose, Curva, Sculpt (com Máscara e Face sets) e Texturização nos outros modos. Numa vista estreita eles se juntam num só botão (≡). Cada espaço de trabalho é um arranjo de áreas pensado para uma tarefa:
| Espaço de trabalho | Para que serve |
|---|---|
| Layout | Modelar e montar a cena: Viewport 3D, Outliner, Propriedades e Linha do tempo. |
| Shading | Materiais: Editor de shader ao lado de uma vista na Prévia do material. |
| UV Editing | Editor de UV ao lado do Viewport 3D (entra no Modo Edição). |
| Animation | Dope Sheet, Editor de gráficos, camadas de animação e Seletor de personagem. |
| AnimGraph | O editor de AnimGraph para montar a lógica de animação. |
As abas podem ser criadas, renomeadas, reordenadas e excluídas (veja Abas de espaço de trabalho). {key:WORKSPACE_NEXT} e {key:WORKSPACE_PREV} trocam de espaço de trabalho. Na parte de baixo, a barra de status mostra, como no Blender, o que cada botão do mouse e as teclas principais fazem no editor sob o mouse (muda ao passar de um editor para outro, ao segurar Shift, Ctrl ou Alt e durante G/R/S, a navegação em primeira pessoa e o arraste de um canto de área), e à direita as estatísticas da cena (objetos, vértices, faces, triângulos e FPS). O que roda em segundo plano (compilar os kernels da GPU, pesos automáticos, o denoiser) aparece ali também, ao lado das estatísticas: o nome, a barra de progresso, um X para cancelar quando dá e "(+N)" quando há mais tarefas; clique para ver a lista de todas. Nada flutua sobre os editores.
Em todo o programa, como no Blender: segurar Shift enquanto arrasta deixa o movimento 10 vezes mais fino (campos numéricos, sliders, rodas de cor, G/R/S e os manipuladores, nodes, keyframes, UVs, F/Shift+F dos pincéis), a partir do ponto em que apertou, sem saltar; o botão do meio do mouse move a vista de todo editor 2D (Ctrl + meio arrastando dá zoom) e rola as listas (Outliner, Propriedades, Manual, Navegador de assets); e em qualquer menu ou lista suspensa aberta basta digitar para buscar os itens (os submenus entram na busca), com Cima/Baixo, Enter e Esc.
Segurando Shift, Ctrl ou Alt (ou mais de um), a barra de status lista os atalhos do keymap em uso com exatamente esses modificadores que valem no editor e no modo sob o mouse (os do editor ou do modo primeiro, depois os da vista e os da janela), como o Blender faz.
@see areas workspaces

## Campos numéricos e contas {#number-fields}
@tags contas expressao unidades soma multiplicacao driver frame cursor continuo arrastar caixinhas
Como no Blender, todo campo numérico (um clique digita o valor; arrastar muda) aceita contas:
| Digite | Resultado |
|---|---|
| 2*3, 10 - 2.5, 90/4, 2**3 | 6, 7,5, 22,5, 8 |
| sqrt(2), sin(pi/2), max(1, 4), round(2.6) | as funções do Python: min, max, abs, floor, ceil, round, sqrt, pow, exp, log, sin, cos, tan, asin, acos, atan, atan2, radians, degrees, clamp, lerp... |
| 1m + 30cm, 1m 30cm, 1ft 6in | 1,3 m e 0,4572 m (quantidades lado a lado somam) |
| 2cm (num campo em mm) | 20 mm: um número sem unidade fica na unidade do campo |
| 45d, 45°, pi/2 rad | graus; rad converte radianos |
| 1min 30s, 500ms, 2lb, 36km/h | tempo, massa e velocidade nos campos dessas grandezas |
| frame * 2 | o quadro atual |
Uma conta inválida (divisão por zero, unidade de outro tipo) deixa o valor como estava e diz o erro na barra de status.
- **Drivers rápidos**: digitar # e uma expressão num campo animável (localização, rotação, escala, influência, propriedade, shape key) cria um driver com ela, como no Blender: #frame segue o quadro, #frame/24 os segundos, #sin(frame/10) oscila. O campo fica roxo; o driver se edita no Editor de drivers.
- **Arrastar sobre caixinhas**: apertar uma caixinha (ou o olho, a câmera, a seta do Outliner, os botões de liga e desliga) e arrastar sobre as outras dá a todas o estado da primeira.
- **Cursor contínuo**: arrastando (G/R/S, os manipuladores, a navegação, nodes, keyframes, UVs), o mouse que chega na borda da área volta pelo lado oposto e o movimento continua sem parar. Desliga em Preferências > Navegação > Teclado e mouse > Cursor contínuo.
@see transform drivers preferences

## Áreas e janelas flutuantes {#areas}
@tags dividir juntar maximizar layout editor tipo janela flutuante
A tela é dividida em áreas, e cada área mostra um editor. Tudo pode ser rearranjado:
- Arraste a fresta entre duas áreas para redimensioná-las.
- O botão de tipo de editor (no canto esquerdo de cada cabeçalho) troca o editor da área e tem as opções de dividir, maximizar, fechar e restaurar o layout padrão.
- Clique com o botão direito na fresta para juntar as duas áreas ou trocar o conteúdo delas.
- Os cantos de cada área são zonas de ação, como no Blender: sobre um canto o cursor vira uma cruz. Arraste do canto para dentro da área para dividi-la (a linha segue o mouse; arrastar na horizontal faz uma divisão vertical e vice-versa) ou para a área vizinha para juntar as duas (a vizinha escurece com uma seta e some). Se a borda da vizinha for maior, ela é dividida antes para alinhar.
- Shift+arrastar um canto copia a área numa nova janela flutuante; Ctrl+arrastar troca o conteúdo da área com a área onde o mouse soltar. Clique direito ou Esc cancela.
- O menu de tipo de editor é organizado em colunas, como no Blender: Geral, Animação, Scripting e Dados. Com o mouse sobre uma área, {key:AREA_TYPE_VIEW3D} (Viewport 3D), {key:AREA_TYPE_SHADER} (shader), {key:AREA_TYPE_GRAPH} (gráficos), {key:AREA_TYPE_PROPERTIES} (Propriedades), {key:AREA_TYPE_OUTLINER} (Outliner), {key:AREA_TYPE_IMAGE} (imagem / UV) e {key:AREA_TYPE_DOPESHEET} (Dope Sheet / linha do tempo) trocam o editor dela.
- {key:AREA_MAXIMIZE} maximiza a área sob o mouse (de novo: volta).
- Janela > Nova janela flutuante abre qualquer editor numa janela que flutua sobre as áreas, em todos os espaços de trabalho. "Duplicar área em nova janela" (no menu do editor) copia a área atual. As janelas se movem pela barra de título.
- Menus, popovers e listas suspensas fecham com qualquer botão do mouse fora deles (inclusive o do meio e os laterais) e quando o mouse se afasta deles.
O layout de cada espaço de trabalho é salvo nas preferências e volta igual na próxima vez.
@see interface quick-favorites

## Abas de espaço de trabalho {#workspaces}
@tags abas tabs espacos de trabalho workspace nova aba renomear duplicar reordenar excluir layout
As abas do topo são espaços de trabalho, como no Blender, e todas podem ser mudadas:
- O + no fim das abas cria uma aba nova: uma cópia da atual (Duplicar a atual) ou uma das abas prontas (Layout, Shading, UV Editing, Animation, 2D Animation, AnimGraph, Hard Surface, Sculpting, Retopology, Texturing, Lighting, Compositing, Video Editing, Rigging). A aba nova entra logo depois da atual.
- Duplo clique numa aba renomeia (Enter confirma, Esc cancela). Nomes repetidos ganham .001, como no Blender.
- Arraste uma aba sobre outra para mudá-la de lugar.
- Botão direito numa aba: Duplicar, Renomear, Restaurar áreas padrão, Adicionar aba, Mover para o início, a esquerda, a direita ou o fim, e Excluir (a última aba fica).
- Cada aba guarda o tipo da aba pronta de onde veio: uma cópia da Sculpting entra no Modo Sculpt como ela, uma cópia da Retopology liga as ferramentas de retopologia.
- {key:WORKSPACE_NEXT} e {key:WORKSPACE_PREV} passam de uma aba para a outra.
- {key:MODE_POSE_TOGGLE} na vista 3D abre a roda de modos do objeto ativo (Objeto, Edição, Pose, Sculpt, Pintura de pesos, Pintura de textura: os que ele tem), como no Blender: um toque deixa a roda aberta para um clique; segurar, apontar e soltar escolhe. No Modo Pose ele volta ao Modo Objeto.
As abas, as áreas de cada uma e a aba ativa ficam nas preferências (userpref.ini), não no .tlend.
@see interface areas interface-defaults

## Salvar e restaurar a interface {#interface-defaults}
@tags salvar preferencias padrao fabrica restaurar startup layout tema interface autossalvar
A interface (abas, áreas, tema, escala, atalhos e o resto das preferências) é salva à parte da cena, como no Blender. Arquivo > Padrões da interface (e o menu no rodapé das Preferências):
- Salvar preferências: grava agora no userpref.ini. Com Salvar preferências automaticamente ligado (o padrão), cada mudança é gravada sozinha; desligado, as mudanças ficam até você salvar (o botão mostra * quando há algo não salvo).
- Restaurar preferências salvas: descarta o que não foi salvo e volta ao userpref.ini.
- Salvar padrão do usuário: a interface atual vira o seu padrão (startup.ini, ao lado do userpref.ini).
- Carregar padrão do usuário: volta ao padrão que você salvou.
- Carregar padrão de fábrica: volta às abas, ao tema e às preferências originais do Tlender, depois de confirmar. Como no Blender, o userpref.ini só muda quando você salvar as preferências.
A cena e o arquivo .tlend nunca mudam com esses comandos.
@see preferences workspaces

## Favoritos rápidos e busca de comandos {#quick-favorites}
@tags favoritos q atalhos menu pesquisar buscar comandos f3 operador
Como no Blender, {key:QUICK_FAVORITES} abre os favoritos rápidos do editor sob o mouse. Cada editor tem a sua lista, e o Viewport 3D tem uma por modo (Objeto, Edição de malha, Edição de armature, Pose, Pintura de pesos).
- Para adicionar: botão direito num item de qualquer menu (ou num botão que tem atalho) > Adicionar aos favoritos rápidos. Num item de um menu como Adicionar, UV, Encaixar ou Aresta também dá para adicionar o menu inteiro, que aparece como submenu.
- Para tirar: botão direito no item dentro do menu de favoritos > Remover dos favoritos rápidos.
- Preferências > Favoritos mostra todas as listas, com botões para subir, descer e remover. As listas ficam no userpref.ini.
{key:SEARCH_MENU} pesquisa todos os comandos: os atalhos que valem no editor sob o mouse e os itens dos menus. Digite parte do nome e Enter executa; botão direito num resultado o adiciona aos favoritos.
@see areas shortcuts preferences

## Arquivos, autossalvamento e recuperação {#files}
@tags salvar abrir novo tlend arquivo recuperar autosave
As cenas são salvas no formato .tlend (texto). Arquivos de versões antigas continuam abrindo.
| Atalho | Ação |
|---|---|
| {key:FILE_NEW} | Nova cena (pergunta se quer salvar as alterações). |
| {key:FILE_OPEN} | Abrir um arquivo .tlend. Também dá para arrastar o arquivo para o executável. |
| {key:FILE_SAVE} | Salvar. A gravação é atômica: uma queda no meio não estraga o arquivo. |
| {key:FILE_SAVE_AS} | Salvar com outro nome. |
O autossalvamento grava a cena de tempos em tempos em autosave.tlend (o intervalo fica nas Preferências). Depois de uma queda, use Arquivo > Recuperar.
@see undo preferences file-format import-export

## Pipeline: ligar arquivos por departamento {#pipeline}
@tags pipeline ligar link anexar append library override sobrescrita estúdio departamento modelagem textura rig animação fx lighting render recarregar versão proxy camada referência asset
Arquivo > Ligar... (Ctrl+Alt+O) liga um .tlend de outro departamento a este arquivo, como o Link + Library Overrides do Blender: os objetos vêm de lá e acompanham as mudanças do arquivo de origem. Arquivo > Anexar... copia os objetos sem link (o Append).
- Cada arquivo tem um departamento (Arquivo > Pipeline: Modelagem, Texturização, Rigging, Animação, FX e simulação, Iluminação, Render e composição, ou Geral). Ele decide o que o arquivo pode sobrescrever nos objetos ligados; a tabela de permissões pode ser mudada à mão.
| Departamento | Sobrescreve |
|---|---|
| Modelagem | geometria, UVs, materiais, transformação, modificadores |
| Texturização | UVs, materiais |
| Rigging | pesos, shape keys, modificadores (Armature), parentesco, propriedades, pose |
| Animação | transformação, pose, actions, propriedades do rigger |
| FX e simulação | modificadores, física |
| Iluminação | materiais, luzes, câmeras |
| Render e composição | materiais, luzes, câmeras, modificadores |
- O fluxo típico: Modelagem > Textura e Rig (em paralelo, cada um liga o modelo) > Animação (liga o rig) > FX > Lighting (liga a animação, e a textura como camada) > Render. Cada departamento trabalha no seu arquivo e o resultado se junta no final.
- Ao salvar, o arquivo guarda só o que é dele: as malhas ligadas sem sobrescrita viram esboços vazios (o arquivo de animação de um personagem pesado fica pequeno) e as sobrescritas (pose, actions, UVs, pesos, materiais...) ficam no arquivo. Ao abrir, as bibliotecas são lidas de novo e as sobrescritas voltam por cima.
- Quando o arquivo de origem muda (o modelador mexeu na malha), o link fica Desatualizado; Recarregar lê de novo mantendo as sobrescritas. Com a mesma topologia, UVs, pesos, shape keys e materiais de face passam exatamente; com outra topologia, pelo ponto mais próximo da superfície (o Data Transfer do Blender), sem refazer o trabalho. Uma mudança grande (metade dos vértices, uma parte que andou muito) marca Conflito: confira o objeto.
- Mudanças que não são do departamento (a UV mudada no arquivo de animação) não são guardadas: voltam à da biblioteca na próxima recarga.
- Como camada: os objetos que já existem (de outro link) recebem só o que o papel do arquivo traz (textura: UVs e materiais; rig: pesos e shape keys; animação: pose, transformação e actions); os outros entram novos.
- Proxy leve (padrão quando a animação liga um rig ou um modelo): malhas reduzidas (com os pesos e as shape keys, a deformação continua na GPU) e materiais simples; a malha cheia continua no arquivo de origem para o lighting e o render.
- Caminho relativo: o link grava //pasta/arquivo.tlend relativo a este arquivo (salve antes); o caminho absoluto fica de reserva.
- Arquivo > Pipeline: o departamento e as permissões, as etapas do pipeline, os arquivos ligados (papel, estado Atualizado / Desatualizado / Conflito / Não encontrado, versão, objetos; Recarregar, Trocar arquivo, Tornar local, Remover), Recarregar tudo, Recarregar sozinho e, do objeto ativo, o que ele sobrescreve com Devolver (volta ao do arquivo de origem).
- Os arquivos ligados são vigiados (também as bibliotecas deles: o rig ligado ao modelo): salvar um deles avisa na barra de status, ou recarrega sozinho.
- Um objeto ligado só entra nos modos que o departamento permite (Modo Pose para a animação, Weight Paint para o rig, Modo Edição para as UVs da textura); os ossos ligados se editam no arquivo de rig.
> Links em ciclo (a liga b, b liga a) são recusados. Arquivos sem pipeline abrem como antes.
@see files import-export collections
## Tela de abertura e arquivos recentes {#splash}
@tags splash abertura inicio recentes novo abrir recuperar versão
Ao abrir, o Tlender mostra a tela de abertura, como a do Blender: a imagem com a versão, Novo arquivo, Abrir e Recuperar a última sessão à esquerda, os arquivos recentes à direita e, embaixo, as notas da versão, o manual, o bug report e as sugestões. Um clique fora dela ou Esc fecha.
- Ajuda > Tela de abertura abre de novo. A caixa "Mostrar ao abrir o Tlender" (também em Preferências > Interface > Abertura, atualizações e relatórios) desliga.
- Abrir um arquivo pela linha de comando (ou arrastando-o para o executável) pula a tela, como no Blender.
- Arquivo > Abrir recente lista os últimos 10 arquivos abertos ou salvos; Limpar a lista esvazia. Um arquivo que sumiu aparece apagado na tela de abertura.
- Quando uma versão nova abre pela primeira vez, um aviso aparece em cima da tela de abertura com Ver as notas e um X para fechar; ele não volta nessa versão.
@see release-notes files updates

## Notas da versão {#release-notes}
@tags novidades changelog versão atualização o que mudou notas
Ajuda > Notas da versão mostra o que mudou em cada versão: as versões à esquerda (a que você usa tem um ponto) e a página à direita, com o resumo, a contagem por tipo (Novo, Melhoria, Desempenho, Correção) e cada item com textos e imagens da interface.
- Clique numa imagem para vê-la no tamanho original.
- Nas otimizações, as tabelas com as colunas Antes e Agora ganham a coluna Ganho (quantas vezes melhor ou pior).
- As notas seguem o idioma da interface (sem a tradução, as em português).
> As notas ficam na pasta data/release_notes ao lado do programa, uma pasta por versão.
@see splash updates

## Atualizações {#updates}
@tags atualizar update versão nova github release download instalar
Ao abrir, o Tlender procura uma versão nova nas releases do GitHub do projeto (só as versões de Release; com **Usar a versão Beta do Tlender** marcado em Preferências > Interface, também as Beta, que terminam em _b, quando forem mais novas que a sua; desmarcado numa Beta, oferece voltar para a Release). Achou, um cartão na cor de destaque do tema aparece na tela de abertura (a versão, um resumo do que mudou e os botões) e um selo "Tlender X disponível" fica na barra de status até atualizar ou pular aquela versão (clique: a janela de atualização; o x: pula a versão). Sem a tela de abertura, a janela pergunta:
| Botão | O que faz |
|---|---|
| Atualizar | Baixa o pacote (com a barra de progresso), confere a assinatura do projeto e instala quando o Tlender fechar; ele abre de novo na versão nova. |
| Depois | Fecha por agora; o selo da barra de status continua. |
| Pular esta versão | Não avisa mais dessa versão (só de uma mais nova). |
| Nunca avisar | Não procura mais ao abrir. |
- Ajuda > Procurar atualizações procura na hora; com uma versão nova, o item vira "Atualizar para o Tlender X...".
- Depois de baixada, "Reiniciar agora" fecha o Tlender (perguntando se quer salvar) e instala.
- Os arquivos substituídos ficam guardados até a instalação terminar: se algo falhar (um arquivo em uso), tudo volta como estava e o aviso aparece na próxima vez.
> Um pacote cuja assinatura não confere nunca é instalado. Sem a chave do projeto na build, Atualizar abre a página da release para baixar à mão.
@see release-notes reports preferences

## Relatórios de bug, de crash e sugestões {#reports}
@tags bug crash erro relatório sugestão github enviar privacidade
Ajuda > Reportar um bug abre uma janela com título, o que aconteceu, os passos e imagens (a captura da janela entra sozinha; cole com Ctrl+V ou arraste arquivos). O relatório é salvo na pasta bugReport ao lado do programa. Quando o Tlender trava, um relatório vai para a pasta crashes e, na próxima vez, um aviso mostra onde está.
- Com o envio configurado, "Enviar também aos desenvolvedores (GitHub)" manda o relatório; no aviso do crash, "Enviar o relatório aos desenvolvedores" manda o texto do crash. Marque "Incluir o minidump (.dmp)" (só até 3 MB) e "Incluir a cena salva no crash" (só se puder compartilhá-la) para mandá-los junto. "Sempre enviar" manda das próximas vezes o texto e o minidump sem perguntar, nunca a cena.
- Ajuda > Enviar sugestão manda uma ideia com o seu nome.
- Antes de enviar, a janela Enviar aos desenvolvedores mostra exatamente o que vai: o texto, os arquivos com o tamanho e o que fica de fora pelos limites do servidor. Nada sai sem você clicar em Enviar.
- O texto perde o seu nome de usuário, a pasta pessoal (vira %USERPROFILE%), o nome do computador e os e-mails. O envio passa por um servidor do projeto: nenhuma chave sua é usada.
- Sem internet (ou com o servidor ocupado), o item espera numa fila e é enviado da próxima vez (Preferências > Interface mostra quantos esperam). Um envio recusado pelo servidor não é tentado de novo e o erro aparece.
@see updates preferences

## Importar e exportar {#import-export}
@tags importar exportar blend blender fbx obj gltf usd alembic ply stl converter versão
Arquivo > Importar e Arquivo > Exportar têm dois grupos de formatos: os padrão (formatos de troca que qualquer programa 3D lê, FBX, glTF, USD, Alembic, OBJ, PLY e STL; veja os tópicos de cada um) e os especiais (o arquivo nativo de um programa específico: o .blend do Blender).
- Importar > Importadores especiais > Blender (.blend): escolha o arquivo; a janela mostra a versão do Blender que o gravou (detectada no próprio arquivo), o que ele contém e as opções (materiais e nodes, animação, armatures, selecionar os importados). A cena do Blender entra na cena atual, convertida para o Tlender; nomes repetidos ganham .001. É um passo de desfazer.
  - Arquivos do Blender 2.70 a 2.79 também abrem: as 20 camadas viram coleções "Collection N" (as que a cena não mostrava ficam ocultas), os grupos viram coleções, as lâmpadas do Cycles tomam a força e a cor do node Emission (Hemi vira Sol), e os materiais do Blender Internal viram um Principled aproximado: cor, especular, dureza como rugosidade, espelho como metálico, transparência (alfa ou vidro com IOR), emissão e as texturas de imagem ligadas à cor (as texturas procedurais do Blender Internal ficam de fora). As luzes seguem a conversão do próprio Blender (Blender Internal ×100, área ×π/4, tamanho do sol como ângulo). O relatório diz o que foi convertido ou descartado. Arquivos anteriores ao 2.70 continuam recusados.
  - Dados linkados de outros .blend (Link do Blender) são lidos das bibliotecas: coleções instanciadas, objetos soltos, overrides de biblioteca (a malha segue o rig do override pelo pai ou pelo modificador Armature) e materiais e actions linkados sozinhos. A biblioteca é procurada no caminho gravado, pelo nome na Pasta das bibliotecas da janela e perto do arquivo; as que faltam aparecem no relatório.
- Exportar > Exportadores especiais > Blender (.blend): a janela pede o arquivo, a versão alvo do Blender e o que incluir. O arquivo é escrito no formato nativo dessa versão; a janela avisa o que aquela versão não guarda.
- Importar, abrir e exportar um arquivo grande mostram a barra de progresso no canto. Importar e abrir têm o botão de cancelar (ou Esc): cancelar deixa a cena como estava, sem passo de desfazer.
- Os formatos padrão abrem uma janela com as opções que o formato usa (escala, eixos, materiais, armatures, animação, intervalo de quadros, caminhos das imagens...), com os padrões do Blender para ele. Importar entra na cena atual e é um passo de desfazer.
- Camadas de animação e o AnimGraph não existem no Blender: com "Fazer bake das camadas e do AnimGraph" o resultado vira uma action por objeto.
> Abra o arquivo exportado na versão escolhida ou numa mais nova. Uma versão mais antiga do Blender pode não abrir o arquivo.
- After Effects (.jsx), em Arquivo > Exportar > formatos especiais: um script que, rodado no After Effects (Arquivo > Scripts > Executar arquivo de script), cria uma composição do tamanho, fps e intervalo do render, com a câmera do render (posição, ponto de interesse, rolagem e zoom pela lente) e um null 3D por objeto selecionado (posição), com uma key por quadro. Escala: 100 px por metro; x para a direita, y para baixo e z para dentro da tela.
- OpenTimelineIO (.otio), em Arquivo > Importar e Exportar > formatos especiais: a timeline do sequenciador para editores de vídeo (Resolve, Premiere, Avid, Hiero). Cada canal com filmes, imagens ou sons vira uma trilha (Vídeo ou Áudio) de clipes e vazios, com o ponto de entrada e o arquivo de cada clipe; strips sem arquivo (efeitos, cor, texto) ficam fora. Importar põe os clipes em canais novos acima dos usados.
@see files bake anim-layers import-fbx import-gltf import-usd import-abc import-obj blend-materials

## FBX {#import-fbx}
@tags fbx autodesk maya 3ds max unity unreal motionbuilder importar exportar ascii binário skin cluster bind pose mixamo
Arquivo > Importar / Exportar > Importadores padrão > FBX (.fbx): o formato de troca da Autodesk (Maya, 3ds Max, MotionBuilder) que Unity, Unreal e quase todo programa 3D leem. O Tlender lê e grava o FBX 7.x do jeito que o Blender lê e grava: um arquivo aberto nos dois programas dá os mesmos objetos, ossos e animação.
### Importar
- Binário (7.1 a 7.7, arrays comprimidos) e ASCII. Unidade e eixos vêm do próprio arquivo (desligue a opção dos eixos do arquivo para escolher frente e cima); a escala multiplica a do arquivo.
- Objetos com a hierarquia e a transformação completa do FBX (pivôs, pré e pós-rotação, ordem de rotação); malhas com n-gons, o primeiro mapa UV, material por face e suavização (pela camada de suavização ou pelas normais: o Tlender suaviza por objeto).
- Materiais Phong/Lambert viram Principled BSDF (cor, rugosidade pelo brilho, metálico, alfa, emissão) com as texturas ligadas; imagens embutidas são extraídas para a pasta arquivo.fbm, ao lado do arquivo.
- Câmeras (lente e filme), luzes pontual, sol e holofote (área vira pontual, como no Blender).
- Armatures: os ossos saem dos LimbNodes e da pose de bind dos clusters (cabeça, cauda e rolagem como o importador do Blender monta), os clusters viram grupos de vértices e a malha ganha o modificador Armature.
- Animação: uma action por pilha, camada e objeto (nome Objeto|Pilha), com uma key linear em cada key do arquivo; a taxa de quadros da cena passa a ser a do arquivo.
- O relatório lista o que o Tlender não tem: blend shapes, cores de vértice, luzes de área, curvas de outras propriedades.
### Exportar
- Binário 7.4 (padrão) ou ASCII. Eixos padrão -Z frente e Y cima, unidade em centímetros com a escala nos objetos raiz (o "All Local" do Blender).
- Só selecionados / só visíveis, materiais e texturas (caminhos Auto, Absoluto, Relativo, Copiar ou Embutir dentro do arquivo), câmeras, luzes, triangular.
- Armatures: um nó por osso, a pose de bind e um Skin com um cluster por osso em cada malha deformada. Aplicar a deformação grava a malha já deformada, sem skin.
- Animação: a transformação de cada objeto e osso em cada quadro do intervalo (camadas, AnimGraph, restrições e drivers incluídos); sem bake, só nos quadros das keys.
> O FBX não tem B-Bones, restrições nem drivers: a pose exportada é a calculada. Restrições que esticam ossos com escala não uniforme (Spline IK) ficam aproximadas.
@see import-export bake anim-layers

## glTF 2.0 {#import-gltf}
@tags gltf glb khronos web three babylon godot unity jpeg importar exportar vrm vroid spring bones
Arquivo > Importar / Exportar > Importadores padrão > glTF 2.0 (.glb/.gltf/.vrm). Segue o importador e o exportador glTF do Blender, com os mesmos padrões: o glTF tem o Y para cima e o Tlender o Z, e a conversão é a do Blender.
- Importar: .glb, .gltf com .bin e texturas separados e .gltf com tudo embutido. Entram nós e hierarquia, malhas (uma face por triângulo; as primitivas viram slots de material), UVs, materiais metallic-roughness (rugosidade no verde e metálico no azul da mesma textura, KHR_texture_transform, samplers, alfa opaco/recorte/mistura, emissão com força, transmissão, IOR, revestimento, aveludado e especular), câmeras, luzes (KHR_lights_punctual, 683 lm/W como o Blender), skins (armatures reconstruídas como o Blender faz, pesos em grupos de vértices e modificador Armature) e animações (uma action por animação e objeto; STEP, LINEAR e CUBICSPLINE com as tangentes).
- Imagens embutidas (no .glb ou em data URI) são extraídas para a pasta "<arquivo>_textures" ao lado do arquivo (ou para a pasta do Tlender em %APPDATA% quando não dá para gravar ali). O Tlender lê PNG e JPEG (baseline e progressivo).
- "Juntar vértices repetidos" (desligado, como no Blender) une os vértices com a mesma posição, normal e pesos (o glTF os separa por guardar a UV por vértice). "Suavizar pelas normais do arquivo" deixa suave o objeto cujas normais são suaves.
- A primeira animação toca; um objeto que ela não move toca a primeira que o move. As outras ficam na lista de actions (Action Editor).
- Exportar: Binário (.glb, padrão), Separado (.gltf + .bin + texturas) ou Embutido (.gltf). As armatures vão com os ossos na pose de repouso (ou na pose atual, quando nada as anima), as malhas com skin em espaço do mundo com até 4 pesos por vértice, as texturas copiadas ou embutidas conforme "Caminhos das imagens". Câmeras e luzes ficam desligadas, como no Blender: ligue na janela.
- A animação é amostrada em cada quadro (LINEAR), uma animação glTF por action, no intervalo da action. Com "Fazer bake" entram também as camadas e o AnimGraph; restrições e drivers sempre entram (o glTF não os tem).
- VRM (.vrm, um .glb): os spring bones (VRMC_springBone do VRM 1.0 e secondaryAnimation do VRM 0.x) viram a Simulação do osso: cada junta é uma Cadeia dinâmica com a rigidez, a gravidade, o arrasto e o raio convertidos (o mesmo equilíbrio e a mesma frequência a 60 quadros por segundo); a última junta de uma mola é só a ponta. Os colisores (esferas e cápsulas) viram ossos colisores: o próprio osso quando a forma é a cápsula dele, senão um osso "<osso>_collider" embaixo dele. Ao exportar, os ossos simulados voltam como VRMC_springBone (uma mola por cadeia, uma junta "<osso>_end" na ponta quando falta) e os ossos colisores como cápsulas; a Mola (jiggle) vai como cadeia (o VRM não tem a mola da cabeça).
> O glTF não tem B-Bones, luzes de área, shape keys nem cisalhamento: B-Bones viram ossos comuns, luzes de área ficam de fora e um pai com escala desigual não passa exato para os filhos. A janela avisa o que ficou de fora.
@see import-export files bake anim-layers

## Rivora Engine (.rasset) {#export-rasset}
@tags real engine rasset jogo game engine exportar esqueleto animação
Arquivo > Exportar > Exportadores especiais > Rivora Engine (.rasset): o formato de troca com a Rivora Engine (versão 1). Um arquivo só, lido no lugar pela engine, com tudo o que a cena (ou só os selecionados / visíveis) tem:
- Nós: cada objeto com o pai e a transformação local; malhas em triângulos separados por material, com normais, UVs e o vértice de origem de cada um.
- Esqueletos: cada armature com os ossos na pose de repouso; a malha deformada por ela leva até 4 pesos por vértice (só os ossos que deformam). Aplicar a deformação grava a malha já deformada, sem pele.
- Materiais metallic-roughness (os valores do Principled BSDF) com as imagens dentro do arquivo, luzes (potência em W) e câmeras (lente, sensor, recorte, profundidade de campo).
- Animação: a transformação de cada objeto e osso em cada quadro do intervalo, tocada em ordem (camadas, AnimGraph, molas, restrições e drivers incluídos). O que não muda guarda um quadro só.
- Eixos e unidades do Tlender: Z para cima, metros, cores lineares. A descrição completa do formato está nas notas do projeto (formato-rasset).
> A versão 1 não tem shape keys nem B-Bones (viram ossos comuns), e um pai com escala desigual não passa exato para os filhos. A janela avisa o que ficou de fora.
@see import-export import-gltf bake

## USD {#import-usd}
@tags usd usda usdc usdz pixar omniverse houdini nvidia apple ar importar exportar skel
Arquivo > Importar / Exportar > Importadores padrão > Universal Scene Description (.usd*): o formato da Pixar, em texto (.usda), binário (.usdc) ou pacote com as texturas (.usdz). O .usd é lido pelo conteúdo. Lido e gravado pelo próprio Tlender, sem a biblioteca da Pixar, como o importador e o exportador do Blender.
- Importar: a cena composta do arquivo entra na cena atual. Sublayers, referências e payloads a arquivos locais (também dentro do .usdz), inherits e as variantes selecionadas no arquivo são seguidos; instâncias viram cópias comuns. Com "Usar os eixos e a unidade do arquivo", o upAxis (Y vira Z) e o metersPerUnit (sem ele, centímetros, como no USD) vão para os objetos de cima.
- Cada Xform vira um vazio e cada malha, câmera, luz ou esqueleto um objeto; um Xform com um só filho desses (sem transformação própria) vira esse objeto, com o nome do filho, como no Blender. As transformações animadas (timeSamples) viram keys.
- Malhas: polígonos, a UV (st, por canto, vértice ou face, com índices), suave ou facetado pelas normais e um slot por material dos GeomSubsets. Materiais UsdPreviewSurface com texturas UsdUVTexture (canais, UsdTransform2d, cor ou dado) viram Principled BSDF. Formas (Cube, Sphere, Cylinder, Cone, Plane) viram malhas.
- Luzes: esfera (pontual; holofote com o ShapingAPI), disco, retângulo e distante, com a potência como no Blender (intensidade x pi, sol x 4) vezes 2^exposure. Câmeras pela distância focal e abertura.
- UsdSkel: o Skeleton vira uma armature (ossos pelos bindTransforms), os pesos viram grupos de vértices com o modificador Armature e o SkelAnimation uma action.
- Exportar: Z para cima e metros como o Blender ("/root" com um Xform por objeto e a malha, câmera, luz ou esqueleto dentro). A variante escolhe o arquivo (Binário .usdc, o padrão, Texto .usda ou Pacote .usdz, com as imagens dentro); uma extensão .usda/.usdc/.usdz diferente é trocada.
- Materiais viram UsdPreviewSurface com as texturas (copiadas para junto do arquivo, ou dentro do .usdz); armatures viram Skeleton com os pesos (só a deformação linear: B-Bones não), ou a malha já deformada com "Aplicar a deformação das armatures".
- Com Animação, cada quadro do intervalo vira uma amostra: camadas, AnimGraph, restrições e drivers saem no resultado.
- O relatório diz o que foi aproximado ou ignorado (outros shaders, PointInstancers, malhas animadas por vértices, prims invisíveis...).
- Atributos da malha: cores (color3f/color4f, displayColor também), outros mapas UV (texCoord2f nos cantos), floats e vetores vão e voltam como primvars (vértice, canto ou face). Objetos que dividem a malha (Alt+D) gravam a malha uma vez e os outros referenciam o prim dela; ao importar, um prim que referencia outro divide a malha com ele.
- Caches (tecido, corpo macio, corda, líquido, partículas): com Animação e "Aplicar a deformação", cada quadro grava os pontos da malha simulada (e a topologia, quando ela muda, como num líquido); as partículas viram um prim Points por emissor (larguras = diâmetros). Ao importar com Animação, uma malha ou Points com pontos animados ganha o modificador Mesh Sequence Cache, que lê o arquivo USD a cada quadro, como no Alembic.
> Formas de controle, restrições, drivers e o seletor de personagem não existem no USD: só o resultado avaliado vai para o arquivo.
@see import-export bake usd-layers

## USD em camadas e MaterialX {#usd-layers}
@tags usd camadas layers sublayers over edição não destrutiva materialx mtlx standard surface openpbr hydra omniverse
Uma cena importada de um arquivo USD continua ligada a ele: o Tlender lembra de qual prim veio cada objeto e cada material. Assim dá para editar a cena e gravar só as edições, como no pipeline de um estúdio, sem achatar o estágio.
- Arquivo > Exportar > USD com "Só as edições, numa camada sobre o arquivo de origem" (aparece quando a cena veio de um USD) grava uma camada nova cujos subLayers apontam para o arquivo de origem. O arquivo de origem e as camadas dele não são regravados.
- A camada diz o que mudou com `over`: objetos movidos (xformOp:transform), ocultos (visibility), apagados (active = false), outro material do estágio no objeto (material:binding) e os valores editados de um material UsdPreviewSurface ou MaterialX. Objetos novos vão para uma camada própria ("_novos1"), também listada nos subLayers.
- Gravar de novo na mesma camada junta as edições novas às de antes. Gravar por cima do arquivo de origem é recusado. A janela mostra quantas edições há de cada tipo.
- Não vão para a camada (o relatório diz quantos): transformações animadas, um pai novo, troca de material em objetos com vários slots e materiais novos. O vínculo é salvo no .tlend; ele segue os objetos pelo nome.
- MaterialX: no Properties > Material, "Exportar .mtlx..." grava o material do slot ativo como um documento MaterialX (Standard Surface), com as imagens (canal, mapa de normal, transformação de UV) e "Importar .mtlx..." lê os materiais de um documento e põe o primeiro no slot ativo. Cada entrada do Principled BSDF tem a sua no modelo, então o material faz ida e volta igual.
- Exportar USD com "MaterialX (além do UsdPreviewSurface)" põe em cada material também a rede MaterialX (outputs:mtlx:surface), que o Hydra, o Houdini e o Omniverse leem. Ao importar, um material que só tem a rede MaterialX vira Principled BSDF por ela.
- OpenPBR (a escolha "OpenPBR" ao lado de "Exportar .mtlx..." e na exportação USD com MaterialX): o modelo de material de troca da indústria (open_pbr_surface). O Principled BSDF segue o OpenPBR de perto: aveludado vira fuzz, a película fina em nanômetros vira micrômetros com thin_film_weight, Specular IOR Level x 2 vira specular_weight. A rotação anisotrópica não tem entrada no OpenPBR (o relatório diz "aproximado"). Um material exportado e lido de volta renderiza igual.
@see import-usd import-export

## Alembic {#import-abc}
@tags alembic abc cache ogawa houdini maya simulação personagem mesh sequence cache modificador importar exportar
Arquivo > Importar / Exportar > Importadores padrão > Alembic (.abc). Alembic guarda caches de animação: a hierarquia de transformações, malhas com os vértices de cada quadro e câmeras. O Tlender lê e grava arquivos Ogawa (o formato de hoje); os HDF5 antigos são recusados com uma mensagem (converta-os com o abcconvert).
- Importar segue o importador do Blender: cada Xform com uma malha ou câmera dentro vira um objeto com o nome do Xform; um Xform sem geometria vira um Empty. Os eixos do arquivo (Y para cima por padrão) e a escala da janela viram os do Tlender. Transformações animadas viram keys lineares em cada amostra (uma action por objeto) e a cena passa a tocar o intervalo do arquivo.
- Malhas: faces na ordem do Blender, o mapa UV "uv", sombreamento suave a menos que as normais do arquivo sejam facetadas, e os face sets viram slots com materiais vazios com o nome de cada um (nomes iguais usam o mesmo material). SubD entra como malha suave. Pontos, curvas e luzes ficam de fora (o relatório diz quantos).
- Malhas com vértices ou topologia animados (simulações, personagens exportados como cache) ganham o modificador Mesh Sequence Cache: a malha é lida do arquivo a cada quadro, com o arquivo aberto e mapeado na memória. Só os vértices são lidos quando a topologia não muda; quando muda (fluidos, Build), a malha do quadro é montada inteira. Entre duas amostras os vértices são interpolados.
- O modificador fica na aba Modificadores do Properties: ligar/desligar (caixa no cabeçalho), arquivo (Procurar), objeto do arquivo, Interpolar vértices e quantas amostras há. Ele é salvo no .tlend; se o arquivo .abc sumir, a malha guardada aparece. Com o cache ligado, um modificador Armature no mesmo objeto espera.
- Exportar escreve um Xform por objeto (no lugar do pai, quando ele também vai) com a malha ou a câmera dentro, todos os quadros do intervalo (tempo = quadro / fps; o passo também vale). Malhas deformadas pela armature (ou por um cache) são gravadas a cada quadro com "Aplicar a deformação"; as outras, uma vez. UVs, normais das malhas facetadas, face sets com o nome dos materiais e Triangular são opções. Armatures e luzes vão como transformações, como no Blender.
- Atributos da malha (cores rgb/rgba, outros mapas UV, floats e vetores) vão e voltam como parâmetros de geometria (.arbGeomParams). Shape keys relativas à Basis vão em parâmetros próprios do Tlender (a Basis e o deslocamento de cada uma, com o nome e o valor) e voltam como shape keys numa malha parada; numa malha animada elas ficam no cache.
- Caches das simulações: tecido, corpo macio, corda e líquido saem a cada quadro (a malha simulada); as partículas viram um objeto Points por emissor (P, id e o raio). Importar um Points dá uma nuvem de pontos com o Mesh Sequence Cache; o painel dele também abre arquivos USD.
> O Blender converte o tempo do arquivo em quadros pela taxa da cena: use a mesma taxa (fps) dos dois lados.
@see import-export timeline armatures properties

## OBJ, PLY e STL {#import-obj}
@tags obj mtl wavefront ply stl impressão 3d malha importar exportar scanner textura
Arquivo > Importar / Exportar > Importadores padrão > Wavefront (.obj), Stanford PLY (.ply) e STL (.stl). Os três trazem só malhas; os padrões são os do Blender (OBJ com -Z para frente e Y para cima; PLY e STL com Y e Z) e a rotação dos eixos e a escala ficam no objeto, como no Blender.
### Wavefront OBJ (.obj + .mtl)
- Importar: um objeto por "o" (Variante: também por "g", tudo num objeto só, ou os grupos "g" como grupos de vértices). Cada objeto leva só os vértices que usa, na ordem do arquivo; n-gons, índices negativos e linhas continuadas com \ são lidos. Faces com vértices repetidos são corrigidas e faces duplicadas saem, como no Validar malhas do Blender.
- Materiais: um slot por "usemtl", na ordem em que aparecem; o .mtl vira Principled BSDF como o Blender converte (Kd, Ks, Ns, Ni, d/Tr, Ke, illum e a extensão PBR Pr, Pm, Ps, Pc, Pcr, aniso). Texturas map_Kd, map_Pr/map_Ns, map_Pm/map_refl, map_d, map_Ke e map_Bump/bump/norm, com -o, -s e -bm; caminhos com espaços. Mapas de dados entram como Não-cor.
- Suavização: pelas normais "vn" do arquivo quando as faces têm (o que o Blender mostra), senão pelo "s"; o Tlender suaviza por objeto, pela maioria das faces.
- Exportar: um "o" por objeto, vértices no espaço do mundo com os eixos e a escala, normais (das faces nos objetos planos, dos vértices nos suaves) e UVs sem repetição, faces agrupadas por material, "s 0/1". O .mtl vai junto (Variante: materiais padrão com Ns/Ka ou PBR com Pr/Pm...), com os caminhos das imagens pelo modo escolhido (Copiar põe as imagens ao lado). Triangular, só selecionados e animação (um arquivo por quadro: nome1.obj, nome2.obj...) são opções.
### Stanford PLY (.ply)
- Importar: ASCII e binário (little e big endian), de qualquer tipo de número; x/y/z, normais nx/ny/nz (suavização), UVs (s/t, u/v, texture_u/v ou uma lista "texcoord" por face). Faces com vértices repetidos ou fora do arquivo saem, como no Blender. Juntar vértices repetidos: o Merge by Distance do Blender (0,0001).
- Exportar: uma malha só com todos os objetos no espaço do mundo; os vértices se separam onde UV ou normal mudam. Variante: binário (padrão) ou ASCII.
### STL (.stl)
- Importar: binário ou ASCII, detectado pelo tamanho do arquivo (um binário cujo cabeçalho começa com "solid" também é lido). Vértices iguais são soldados (Juntar vértices repetidos desligado deixa os triângulos soltos) e triângulos degenerados saem. Todas as partes "solid" de um ASCII entram no mesmo objeto.
- Exportar: os triângulos de todos os objetos num arquivo, com a normal de cada faceta. Variante: binário (padrão) ou ASCII.
> O Tlender não guarda cores por vértice nem arestas soltas: o relatório diz quantas foram deixadas de fora (linhas "l" do OBJ, elementos "edge" do PLY, cores do PLY e do OBJ).
@see import-export shading uv-editor

## Desfazer e refazer {#undo}
@tags ctrl z historico desfazer refazer
{key:UNDO} desfaz e {key:REDO} refaz. São guardados até 64 passos, cada um com a cena inteira (objetos, malhas, materiais, armatures, animações, camadas, AnimGraphs e o modo). A barra de status mostra o nome do passo desfeito.
Cliques que não mudam nada (um clique num manipulador sem arrastar, por exemplo) não criam passos.

## Duplicar, copiar e colar {#duplicate-copy}
@tags shift d alt d ctrl c ctrl v duplicar copiar colar copybuffer clonar ligado instancia campo valor
Como no Blender, Shift+D duplica no editor sob o mouse e já começa a mover a cópia: clique ou Enter confirma, Esc ou o botão direito cancela só o movimento (a cópia fica). Ctrl+C e Ctrl+V copiam e colam. Cada operação é um passo de desfazer.
| Onde | Shift+D | Ctrl+C / Ctrl+V |
|---|---|---|
| Viewport 3D, Modo Objeto | {key:DUPLICATE} duplica os objetos (malha, armature e actions copiadas; os filhos de um pai duplicado junto ficam com a cópia). {key:DUPLICATE_LINKED} duplica ligado: a cópia usa a mesma malha. | {key:COPY_OBJECTS} / {key:PASTE_OBJECTS}: os objetos selecionados vão para um buffer (copybuffer.tlend nas preferências), então colar funciona também em outro Tlender aberto. Os colados ficam no mesmo lugar, com nomes .001. |
| Modo Edição da malha | {key:EDIT_DUPLICATE}: vértices, arestas e faces selecionados, com UVs, pesos, seams e slots. | — |
| Modo Edição da armature | {key:EDIT_DUPLICATE}: os ossos selecionados ("Osso.001"); um par .L/.R ganha o mesmo número e segue o espelho X. | — |
| Modo Pose | — | {key:POSE_COPY} / {key:POSE_PASTE}; {key:POSE_PASTE_FLIPPED} cola espelhado. |
| Outliner | — | {key:OUTLINER_COPY} / {key:OUTLINER_PASTE}: o mesmo buffer de objetos. |
| Editor de shader | {key:NODE_DUPLICATE}; {key:NODE_DUPLICATE_KEEP_INPUTS} mantém as ligações de entrada. | {key:NODE_COPY} / {key:NODE_PASTE}: entre materiais, colados no mouse. |
| AnimGraph | {key:AGE_DUPLICATE} | {key:AGE_COPY} / {key:AGE_PASTE}: entre grafos (os parâmetros vão pelo nome). |
| Dope Sheet, Graph Editor, linha do tempo | {key:AE_DUPLICATE} duplica os keyframes e move (no Graph Editor, tempo e valor). Na faixa dos marcadores, duplica os marcadores. | {key:AE_COPY} / {key:AE_PASTE} no quadro atual; {key:AE_PASTE_FLIPPED} cola espelhado. |
| Editor de UV | — | {key:UVE_COPY} / {key:UVE_PASTE}: as UVs das ilhas selecionadas vão para as ilhas com as mesmas faces. |
| Seletor de personagem | {key:PKR_DUPLICATE} | — |
| Propriedades, restrições | {key:PROPS_CON_DUPLICATE} com o mouse sobre o painel duplica a restrição. A seta do cabeçalho tem Duplicar e Copiar para selecionados. | — |
Campos de propriedades: com o mouse sobre um número, Ctrl+C copia o valor como texto e Ctrl+V cola (de qualquer programa); Ctrl+Alt+C e Ctrl+Alt+V copiam e colam o vetor inteiro ("[1, 2, 3]"). Sobre uma cor, Ctrl+C copia "[r, g, b, a]". Materiais: a seta ao lado dos slots tem Copiar material, Colar material e Copiar material para selecionados.
@see undo outliner edit-mode bones-edit shader-editor animgraph-editor graph-editor uv-editor

## Navegador de assets {#asset-browser}
@tags asset assets biblioteca content browser shelf substance unreal favoritos colecoes miniatura arrastar importar
@keymap ASSETS
O Navegador de assets (botão de editor de qualquer área, {key:AREA_TYPE_ASSETS}, ou a gaveta {key:ASSET_DRAWER}) mostra os assets das bibliotecas, como o Content Browser da Unreal. Na aba Shading ele fica ao lado do Editor de shader.
- À esquerda, as fontes: Favoritos, as bibliotecas com as suas pastas (arrastar um asset para uma pasta move; para outra biblioteca, copia) e as Coleções (+ cria; soltar um asset numa coleção o coloca nela).
- Em cima: Adicionar (nova pasta, importar arquivos, marcar a seleção, o material ativo ou a pose como asset), Importar, Salvar tudo, voltar / avançar / pasta de cima e o caminho clicável.
- Filtros escolhe os tipos (cada tipo ativo vira um chip; o clique no chip o tira); a busca aceita palavras sem acento e caixa e a sintaxe da Unreal: -palavra, "frase", A | B, parênteses, NOT, Type=Material, Tag=metal, Name=, Path=, Author=, Lib=, Ext=, Fav=1, Collection=, +exato, começo..., ...fim e comparações como Size>2MB, width>=2048 ou triangles<5000. Com texto, a busca olha a pasta e as subpastas.
- A grade (ou a lista) mostra as subpastas primeiro e os assets com miniatura, a faixa colorida do tipo e o nome. Ctrl+roda ou o controle do rodapé mudam o tamanho. Clique seleciona, Ctrl alterna, Shift seleciona um intervalo; a estrela marca favorito; parar o mouse mostra os detalhes (tipo, caminho, tamanho, data, tags, metadados).
- Duplo clique ou Enter aplica: objetos e modelos vão para o cursor 3D, materiais para o objeto ativo, imagens viram textura do material. Arrastar para a Viewport 3D solta na superfície sob o mouse (sobre um objeto: o material, a imagem ou a pose vão para ele), para o Editor de shader cria o node (imagem) ou aplica o material, para um slot de material ou uma linha do Outliner aplica ali.
- O botão direito abre Aplicar, Renomear ({key:RENAME}), favorito, coleções, Copiar para outra biblioteca (com as dependências), Recriar miniatura, Dependências e referências, Mostrar na pasta e Apagar.
- Arrastar arquivos do Windows para o navegador os importa na pasta aberta; arrastar um objeto do Outliner para a grade o marca como asset.
- O estilo Shelf (botão Configurações, ou o do próprio Shelf para voltar) mostra o navegador como a prateleira do Substance Painter: categorias à esquerda (Materiais, Materiais inteligentes, Máscaras inteligentes, Pincéis, Alphas, Texturas, Procedurais, Filtros, Ambientes, Modelos, Animação, as que têm algum tipo), a biblioteca, o filtro de tipo, a busca e uma grade compacta.
@see asset-libraries duplicate-copy import-export

## Bibliotecas e pacotes de assets {#asset-libraries}
@tags asset biblioteca pacote tlpack projeto usuario embutida marcar compactar migrar
Uma biblioteca é uma pasta. Os assets dela ficam num pacote (library.tlpack): os arquivos são guardados em blocos com hash, e um bloco igual é guardado uma vez (a mesma textura em cem materiais ocupa o espaço de uma), comprimidos quando isso ajuda. As gravações são incrementais e atômicas: uma queda no meio deixa a versão anterior. Os arquivos soltos da pasta (imagens, modelos, .tlend) aparecem como assets também, e as subpastas como pastas.
- Projeto: a pasta Assets ao lado do .tlend aberto (criada no primeiro asset gravado).
- Biblioteca do usuário: a pasta Library das configurações do Tlender, ou outra nas Preferências > Salvar e carregar > Bibliotecas de assets, onde também entram mais pastas.
- Embutida: primitivas, materiais prontos (plásticos, metais, vidro, procedurais) e um HDRI de estúdio, só leitura.
- Marcar como asset (menu Editar, menu de contexto da viewport e do Outliner, menu do slot de material, biblioteca de poses, action do Dope Sheet) guarda a seleção, o material, a pose ou a action na pasta aberta no navegador (ou na biblioteca do usuário). As imagens dos materiais vão junto e viram assets de textura (dependências).
- Tipos: Objeto, Material, Textura, HDRI, Action, Pose e Modelo 3D (.blend, FBX, glTF, USD, Alembic, OBJ, PLY, STL; um .gltf leva o .bin e as texturas, um .obj o .mtl e os mapas). Outros módulos registram os seus tipos.
- As miniaturas são feitas em segundo plano (imagens lidas numa thread, objetos e materiais renderizados pelo path tracer, os materiais da texturização pelo renderizador próprio das miniaturas) e guardadas no pacote; as de bibliotecas só leitura ficam no cache.
- Ids são estáveis: renomear ou mover mantém o id, e um arquivo solto movido deixa um redirecionador. Copiar para outra biblioteca (migrar) leva as dependências.
- Favoritos e coleções são do usuário e valem para todas as bibliotecas. O menu de uma biblioteca na árvore mostra o tamanho do pacote e Compactar o pacote (libera o espaço de assets apagados).
@see asset-browser preferences

## Preferências {#preferences}
@tags configuracoes tema idioma escala atalhos teclado mapa navegacao fps vsync
Editar > Preferências ({key:PREFERENCES}). Tudo é salvo em %APPDATA%\Tlender\userpref.ini.
- Interface: escala, tema, dicas e o idioma (Português, English, Español), que troca na hora. Tema e Personalizar: o editor de cores e as predefinições de outros programas (veja Temas e predefinições de interface).
- Viewport: grade, FPS na tela, V-Sync e limite de quadros por segundo, tamanho do gizmo dos manipuladores, tamanho do pixel da viewport renderizada (Qualidade), skinning na GPU e influências por vértice.
- Navegação: sensibilidade, inverter o zoom, orbitar em torno da seleção, zoom na posição do mouse, emular o teclado numérico e o mouse de 3 botões, e o cursor contínuo (o mouse que chega na borda volta pelo outro lado durante um arraste).
- Mapa de teclas: todos os atalhos, com busca, aviso de conflito e botão de restaurar o padrão.
- Favoritos: as listas dos favoritos rápidos de cada editor, para reordenar e remover.
- Autossalvamento: ligar e escolher o intervalo.
- Preferências e interface: Salvar preferências automaticamente e os padrões do usuário e de fábrica (veja Salvar e restaurar a interface). O menu no rodapé da janela tem os mesmos comandos.
@see shortcuts files

## Temas e predefinições de interface {#themes}
@tags tema cores maya unreal houdini cinema 4d c4d sfm source filmmaker modo xsi keymap atalhos layout personalizar ocultar conta-gotas xml
Preferências > Tema e Preferências > Personalizar deixam o Tlender com a cara, os atalhos e as abas que você quiser.
- Temas prontos: Blender Escuro (padrão), Blender Claro, Escuro profundo, Blender 2.7x, Escuro mínimo, Branco (para impressão), Alto contraste, e os de outros programas: Maya, Unreal Engine, Houdini, Cinema 4D, Source Filmmaker, Modo e Softimage XSI. As cores são aproximações das interfaces escuras padrão de cada programa (fundos, campos, texto, a cor de seleção e as cores de seleção da viewport).
- Editor de tema: todas as cores, em grupos (Interface, Painéis e listas, Botões e campos, Ícones, Linha do tempo e animação, Editor de nodes, Viewport 3D), com busca. Cada cor tem o seletor (com alfa), o conta-gotas (clique em qualquer lugar da janela para pegar a cor; Esc cancela) e o botão de voltar à cor da predefinição. As cores mudadas aparecem destacadas e ficam salvas como edições sobre a predefinição.
- Tema claro: a base do estilo (texto escuro em fundo claro).
- Importar tema do Blender (.xml): lê um tema exportado pelo Blender (Preferências > Temas) e guarda uma cópia na pasta de temas do Tlender (%APPDATA%\Tlender\themes), que aparece em Seus temas. Exportar tema grava um .xml que o Blender também abre. Salvar como tema guarda o tema atual com um nome.
- Predefinições de interface (Personalizar): Blender (padrão), Maya, Unreal Engine, Cinema 4D, Houdini e Source Filmmaker. Escolha o que aplicar (Tema, Atalhos, Navegação, Abas e áreas) e clique em Aplicar. Uma janela pergunta se mantém: sem resposta em 20 segundos, a interface anterior volta. Blender (padrão) volta ao original. Em Atalhos, Keymap de... troca só os atalhos e a navegação.
- Navegação (Preferências > Navegação > Estilo de navegação): Blender (botão do meio), Alt + mouse (Maya, Cinema 4D: Alt + esquerdo orbita, Alt + meio desloca, Alt + direito dá zoom), Espaço ou Alt + mouse (Houdini), e Voo com o botão direito (Unreal, SFM: segure o botão direito e voe com W/A/S/D, E/Q sobe e desce, Shift mais rápido; um clique sem mover abre o menu de contexto).
- Maya: Q/W/E/R selecionar, mover, rotacionar, escalar; F enquadra a seleção e A tudo; S insere keyframe; Espaço maximiza a área; Alt+V reproduz; vírgula e ponto vão de keyframe em keyframe; 4/5/6/7 aramado, sólido, material, renderizado; F8 Modo Edição; F9/F10/F11 vértice, aresta, face; Ctrl+D duplica; P define o pai; Z e Shift+Z desfazem e refazem.
- Unreal Engine: Q/W/E/R; F foca; G vista de jogo (sobreposições); Alt+2/3/4/5 aramado, sólido, renderizado, material; Alt+G/H/J/K perspectiva, frente, topo, lado; F11 maximiza; Ctrl+Espaço a gaveta de assets; Ctrl+D ou Ctrl+W duplica; H oculta e Ctrl+H mostra.
- Cinema 4D: E/R/T mover, rotacionar, escalar; 9 selecionar; D extrudar; S ou O enquadra a seleção, H a cena; F1–F4 perspectiva, topo, direita, frente; Shift+C os comandos (F3); Shift+R renderiza; F8 reproduz; F9 keyframe; Alt+G agrupa em coleção.
- Houdini: S/T/R/E selecionar, mover, rotacionar, escalar; H enquadra tudo e G a seleção; Tab adiciona; W alterna o aramado; Espaço ou Alt + mouse navega (Ctrl+↑ reproduz).
- Source Filmmaker: Q/W/E/R; F enquadra a seleção; F2/F3 trocam a área para o Dope Sheet (Motion Editor) e o Editor de gráficos; Espaço reproduz; o botão direito voa.
- Os atalhos de toda predefinição são conferidos sem conflitos. As ações que uma predefinição tira de uma tecla continuam nos menus, na busca (F3) e em Preferências > Atalhos.
- Editar a interface: com o Modo de edição da interface ligado (Personalizar), os itens ocultos aparecem apagados e uma faixa no pé da janela avisa. O botão direito num item de menu oculta ou mostra o item (fora do modo também), o botão direito num botão das barras de ferramentas o oculta ou move dentro do seu grupo, e o olho no cabeçalho de um painel o oculta. Itens ocultos lista tudo o que está escondido, com Mostrar e Mostrar tudo. Barras de ferramentas lista cada barra já vista, com o olho e setas para reordenar. Abas renomeia, reordena, exclui e adiciona abas.
- Suas predefinições: Salvar a interface atual guarda o tema, os atalhos, a navegação, as abas e a personalização num arquivo (%APPDATA%\Tlender\presets\interface); Aplicar volta a ela, com a mesma confirmação.
@see preferences interface-defaults workspaces viewport-navigation shortcuts

## Modo Maya {#maya-mode}
@tags maya modo perfil icones ícones shelf tool box attribute editor hotbox hypershade
O perfil Maya (seletor no topo, à direita da barra de menus) deixa o Tlender parecido com o Maya. O que ele traz além do tema, dos atalhos e das faixas da janela:
- Ícones do perfil: o Shelf, a Tool Box e as ferramentas usam desenhos próprios no estilo colorido do Maya (feitos para o Tlender, nenhum copiado). Um ícone que o perfil não desenhou fica com o do Tlender. Preferências > Personalizar > Ícones do perfil liga e desliga e diz quantos ícones vêm do perfil. Os outros perfis, o Blender incluído, usam os ícones de sempre.
- O Shelf mostra os botões como ícones (o nome aparece ao passar o mouse); os do perfil cobrem todos os botões do Shelf e da Tool Box, inclusive as ferramentas de malha, de escultura e de pintura.
- Attribute Editor: as Propriedades mostram o objeto ativo em abas por nó, como no Maya: o transform (o objeto), o shape (os dados), um input por modificador (o último a rodar primeiro) e um material por material dos slots. Cada aba usa os mesmos campos das Propriedades. "Abas do Tlender", no pé, volta às abas de sempre naquele painel (Render, Cena, Mundo...); "Voltar ao Attribute Editor" volta.
- Hotbox: segure o Espaço (um toque continua maximizando o painel). Em volta do mouse aparecem os menus da barra, os do conjunto de menus ativo (no centro, o nome dele) e os outros conjuntos. Abra um menu, pare sobre um item e solte o Espaço: o item roda. Fora dos menus há cinco zonas (Views em cima, Show à direita, Panels embaixo, Selection à esquerda, Shading no centro): apertar o botão esquerdo numa delas abre o marking menu dela. Esc fecha sem rodar nada.
- Aba de materiais (Hypershade): o Shader Editor tem à esquerda o navegador de materiais. Criar faz um material de um tipo (Superfície padrão, Lambert, Blinn, Phong; todos sobre o Principled BSDF) e o deixa escolhido; cada material da cena é uma amostra (um clique mostra os nodes dele quando o objeto ativo o tem). O botão direito numa amostra abre o marking menu do material: para cima atribui à seleção, para a direita mostra os nodes, para baixo seleciona os objetos que o usam, para a esquerda duplica. Tudo sem sair da aba. No marking menu do objeto (botão direito na vista), a direção sudeste é Atribuir material novo, com os quatro tipos.
@see themes workspaces

## Painel lateral (N) {#sidebar}
@tags painel lateral sidebar n abas item ferramenta vista propriedades redimensionar
A vista 3D, o Editor de imagem, o Editor de UV, o Shader Editor e o Graph Editor têm o mesmo painel lateral, à direita, como o Blender:
- Fechado, um pequeno + na borda direita, logo abaixo do cabeçalho, mostra que ele existe: clique para abrir, ou arraste para dentro e ele abre já com a largura arrastada. {key:SIDEBAR} (e o N de cada editor) abre e fecha.
- Aberto, ele tem o título da aba, um X para fechar, o conteúdo (rola com a roda) e as abas verticais na borda direita. Arraste a borda esquerda para mudar a largura.
- Vista 3D: Item (transformação do objeto ativo, do osso ativo no Modo Pose ou a mediana da seleção no Modo Edição, e as dimensões), Ferramenta (a ferramenta ativa, pivô, orientação, encaixe e Auto Merge) e Vista (campo de visão, distância, alvo e o cursor 3D). Os modos que guardam ajustes aqui vêm primeiro: Sculpt (o pincel), Retopo (alvo, overlay e retopologia automática) e Rig (as propriedades e os módulos do rig). No Modo Sculpt e na aba Retopology o painel abre sozinho na aba do modo.
- O gizmo de navegação fica à esquerda do painel aberto.
- Editor de imagem: Imagem. Editor de UV: Imagem (o seletor, o fundo e a grade UDIM) e UV (a mediana das UVs selecionadas, editável). Shader Editor: Node (o rótulo e os ajustes do node ativo). Graph Editor: F-curve (a extrapolação da curva ativa e o quadro, valor, interpolação, easing, alças e tipo do keyframe ativo).
@see areas interface viewport-navigation

# Primeiros passos {#first-steps}
Um tutorial curto com as cinco tarefas de quem está começando: modelar, pôr material, criar um rig, animar um ciclo e renderizar um vídeo. Faça na ordem ou vá direto à que precisa.

## Comece aqui {#start-here}
@tags tutorial iniciante primeiro comecar exemplo projeto aprender
![A tela ao abrir: a vista 3D no meio, a lista de objetos e as Propriedades à direita e a linha do tempo embaixo.](inicio-tela.png)
- Vista 3D: onde você vê e edita a cena. Uma cena nova tem um cubo, uma câmera e uma luz.
- Lista de objetos (canto superior direito): tudo o que está na cena. Clicar num nome seleciona o objeto.
- Propriedades (abaixo da lista): abas com ícones; pare o mouse sobre um ícone para ler o nome da aba.
- Linha do tempo (embaixo): os quadros da animação.
Os atalhos valem com o mouse sobre a vista 3D. {key:UNDO} desfaz.
Para ver um resultado pronto, abra um projeto de exemplo (a tela de abertura também tem estes dois). Eles abrem sem nome: use Salvar como para guardar a sua cópia, e o original não muda.
- [Abrir o exemplo: caneca](example:mug), com modelo, material, luz e câmera.
- [Abrir o exemplo: bola quicando](example:bounce), um ciclo de animação.
As cinco tarefas: [modelar](#start-model), [material](#start-material), [rig](#start-rig), [animar](#start-animate) e [renderizar um vídeo](#start-render).
@see interface viewport-navigation selection transform

## 1. Modelar uma caneca {#start-model}
@tags tutorial modelar caneca cilindro toro solidify espessura iniciante
![O cilindro sem a tampa, o modificador Solidify dando a espessura e o toro como alça.](inicio-modelar.png)
- Clique no cubo e aperte {key:DELETE}.
- {key:ADD_MENU} > Malha > Cilindro.
- {key:TOGGLE_EDIT} entra no Modo Edição. {key:SELECT_FACE} passa a selecionar faces: clique na tampa de cima e aperte {key:DELETE}, que apaga a face. {key:TOGGLE_EDIT} volta.
- Nas Propriedades, aba Modificadores > Adicionar modificador > Gerar > Solidify. Em Espessura, ponha 0,12.
- Alça: {key:ADD_MENU} > Malha > Toro. Com o mouse sobre a vista, digite em sequência e confirme cada um com Enter: {key:SCALE} 0.6; {key:ROTATE} X 90; {key:GRAB} X 1.55.
> A alça pode ficar como um objeto separado. Para juntar os dois num só, primeiro aplique o Solidify (no menu do modificador, Aplicar), clique na alça, Shift + clique no corpo da caneca e aperte {key:JOIN}.
Próxima tarefa: [pôr um material](#start-material).
@see edit-mode transform selection

## 2. Pôr um material {#start-material}
@tags tutorial material cor textura atribuir iniciante
![A aba Material com a Cor base mudada e a vista em Prévia do material.](inicio-material.png)
- Clique no objeto e abra a aba Material nas Propriedades.
- Se não houver material, clique em Novo.
- Em Superfície, mude a Cor base.
- Para ver rugosidade e metal, clique em Prévia do material, nos botões de sombreamento no alto da vista 3D.
Uma segunda cor em algumas faces:
- Na aba Material, clique em + (novo slot) e depois em Novo; escolha a outra Cor base.
- {key:TOGGLE_EDIT}, depois {key:SELECT_FACE}; clique nas faces (Shift soma).
- Clique em Atribuir e volte com {key:TOGGLE_EDIT}. O botão Atribuir só aparece no Modo Edição.
Próxima tarefa: [criar um rig](#start-rig).
@see viewport-shading edit-mode

## 3. Criar um rig {#start-rig}
@tags tutorial rig esqueleto armature auto rig humano pesos automaticos pose iniciante
![O meta-rig Humano com Na frente ligado, para ver os ossos através da malha.](inicio-rig.png)
Tenha um personagem de uma malha só, em pé na origem do mundo, de frente para o -Y.
- {key:ADD_MENU} > Armature > Humano.
- Na aba Dados das Propriedades, ligue Na frente para ver os ossos através da malha.
- {key:TOGGLE_EDIT}: selecione as pontas dos ossos e mova com {key:GRAB} até as juntas do personagem. {key:TOGGLE_EDIT} volta.
- Na aba Dados, clique em Gerar rig.
- Clique na malha, depois Shift + clique no rig gerado (a ordem importa: o rig por último).
- {key:PARENT_SET} > Com pesos automáticos. A barra de status diz se deu certo ou o que falta.
- Com o rig selecionado, {key:MODE_POSE_TOGGLE} > Modo Pose. Selecione um controle e gire com {key:ROTATE}: a malha acompanha.
Próxima tarefa: [animar um ciclo](#start-animate).
@see bones-edit pose-mode weight-paint

## 4. Animar um ciclo curto {#start-animate}
@tags tutorial animar ciclo repetir loop keyframe quique extrapolacao iniciante
![A linha do tempo com os keyframes do cubo que sobe e desce.](inicio-animar.png)
Este ciclo faz um objeto subir e descer sem parar (numa pose, os passos são os mesmos, no Modo Pose).
- Na linha do tempo, ponha Fim = 25.
- Vá ao quadro 1, selecione o objeto e, com o mouse sobre a vista 3D, aperte {key:INSERT_KEY}.
- Vá ao quadro 13, mova com {key:GRAB} Z 2 e Enter, e aperte {key:INSERT_KEY}.
- Na linha do tempo, clique no key do quadro 1 para selecioná-lo; botão direito > Copiar.
- Vá ao quadro 25; botão direito > Colar.
- Na linha do tempo, botão direito > Selecionar todos; botão direito > Extrapolação > Ciclo.
- Volte o Fim para 24 e aperte {key:PLAY} para tocar. O quadro 25 repete o 1, por isso fica fora do intervalo.
> A linha do tempo só vai até o Fim: por isso ele fica em 25 enquanto você cola o último key.
Veja pronto: [abrir o exemplo: bola quicando](example:bounce). Próxima tarefa: [renderizar um vídeo](#start-render).
@see timeline keyframes interpolation

## 5. Renderizar um vídeo {#start-render}
@tags tutorial render renderizar video mp4 avi animacao gravar pasta iniciante
![A aba Render: o resumo do que será gravado e o botão para gravar um vídeo.](inicio-render.png)
- Abra a aba Render nas Propriedades. Abaixo dos botões há um resumo: quantos quadros, em que formato e onde. Uma cena nova grava imagens PNG, uma por quadro.
- Clique em Gravar um vídeo MP4 (no Android o botão grava AVI).
- Na aba Saída, confira a pasta, o Início, o Fim e a resolução.
- Menu Renderizar > Renderizar animação..., confira o resumo e clique em Renderizar. {key:RENDER_ANIMATION} começa direto, sem perguntar. Esc para o render.
- No fim, a janela do render mostra o que foi gravado: no Windows, o botão Abrir a pasta; no Android, Salvar uma cópia...
Para treinar sem montar a cena: [abrir o exemplo: bola quicando](example:bounce).
@see camera-view welcome

# Viewport 3D {#viewport}
O Viewport 3D é onde a cena é vista e editada. Este capítulo cobre a navegação, a seleção e as transformações.

## Navegar na vista {#viewport-navigation}
@tags orbitar zoom mover vista numpad camera navegacao mouse
| Mouse ou tecla | Ação |
|---|---|
| Botão do meio | Orbitar. |
| Shift + botão do meio | Mover a vista (pan). |
| Roda | Zoom. |
| {key:VIEW_FRONT} / {key:VIEW_RIGHT} / {key:VIEW_TOP} | Vistas de frente, direita e topo (com Ctrl: trás, esquerda, baixo). |
| {key:VIEW_PERSP_ORTHO} | Alterna perspectiva e ortográfica. |
| {key:VIEW_ORBIT_LEFT} / {key:VIEW_ORBIT_RIGHT} / {key:VIEW_ORBIT_UP} / {key:VIEW_ORBIT_DOWN} | Orbita em passos. |
| {key:VIEW_SELECTED} | Enquadra a seleção. |
| {key:VIEW_ALL} | Enquadra tudo. |
| {key:VIEW_CAMERA} | Olha pela câmera. |
O gizmo de eixos no canto superior direito também gira a vista (clique num eixo para alinhar). Os botões abaixo dele fazem zoom e pan arrastando. Sem teclado numérico ou sem botão do meio, ligue as emulações nas Preferências > Navegação.
@see walk camera-view selection

## Navegação em primeira pessoa {#walk}
@tags walk wasd andar voar primeira pessoa
{key:WALK} (o Walk do Blender; no teclado ABNT2, Shift + a tecla à esquerda do 1) prende o mouse e anda pela cena como num jogo:
| Tecla | Ação |
|---|---|
| Mouse | Olhar em volta. |
| W / A / S / D | Andar para a frente, esquerda, trás e direita (voando na direção do olhar). |
| E ou Espaço / Q | Subir / descer. |
| Shift / Alt | Correr / andar devagar. |
| Roda | Muda a velocidade. |
| Clique ou Enter | Confirma a nova vista. |
| Clique direito ou Esc | Volta à vista de antes. |
Vendo pela câmera ({key:VIEW_CAMERA}), o Walk move a própria câmera. Ao confirmar, o auto-keying grava a posição e a mudança vira um passo de desfazer.
@see viewport-navigation camera-view

## Selecionar {#selection}
@tags clique caixa selecionar tudo inverter ciclar raio x
- Clique seleciona; Shift + clique soma ou tira da seleção.
- Arraste num espaço vazio (ferramenta Selecionar) para selecionar por caixa.
- Ctrl + botão direito arrastando desenha um laço e soma à seleção o que está dentro; com Shift, tira (objetos, malha e ossos). Um clique sem arrastar continua sendo Extrudar até o cursor na malha em edição.
- {key:SELECT_ALL} seleciona tudo, {key:DESELECT_ALL} desmarca e {key:SELECT_INVERT} inverte.
- Clicar de novo no mesmo ponto troca para o objeto de trás (útil com objetos sobrepostos ou ossos dentro da malha).
- Com o raio X ligado ({key:XRAY}) as malhas ficam transparentes e o que está escondido atrás pode ser selecionado.
O objeto ativo (o último clicado) aparece num laranja mais claro: é ele que as Propriedades mostram.
@see transform outliner

## Mover, rotacionar e escalar {#transform}
@tags g r s transformar eixo plano encaixar snap trackball limpar
{key:GRAB} move, {key:ROTATE} rotaciona e {key:SCALE} escala a seleção seguindo o mouse. Durante a transformação:
| Tecla | Ação |
|---|---|
| {key:MODAL_AXIS_X} / {key:MODAL_AXIS_Y} / {key:MODAL_AXIS_Z} | Restringe a um eixo da orientação escolhida (de novo: Global, ou Local se a escolhida for Global; de novo: livre). |
| {key:MODAL_PLANE_X} / {key:MODAL_PLANE_Y} / {key:MODAL_PLANE_Z} | Restringe ao plano dos outros dois eixos. |
| Ctrl | Encaixa: 0,1 m, 5° ou 0,1 de escala. |
| Números (0-9, ., -) | Digita o valor: G 2 move 2 m, R 90 gira 90° a mais, S 0.5 escala pela metade; - troca o sinal e / inverte (1/x). Com um eixo, o valor vai nele; livre, Tab passa para Y e Z. O mouse para de valer enquanto há números. |
| Tab / Ctrl+Tab | O próximo ou o valor anterior. |
| Backspace / Ctrl+Backspace | Apaga um caractere / o valor inteiro (tudo apagado: o mouse volta a valer). |
| = ou um operador (+ * ( ) | Modo expressão: a conta inteira com unidades (=1m+30cm, 90*2, sqrt(2)); X, Y e Z viram letras. |
| G / R / S | Troca de transformação no meio; R R vira trackball. |
| Clique ou {key:MODAL_CONFIRM} | Confirma. |
| Clique direito ou {key:MODAL_CANCEL} | Cancela. |
{key:CLEAR_LOCATION}, {key:CLEAR_ROTATION} e {key:CLEAR_SCALE} zeram localização, rotação e escala. Objetos filhos de um objeto selecionado vão junto com o pai.
@see manipulators pivot cursor3d

## Manipuladores {#manipulators}
@tags gizmo ferramenta mover rotacionar escalar transformar global local
A barra de ferramentas à esquerda da vista tem Selecionar, Mover, Rotacionar, Escalar e Transformar (as três juntas). Com uma delas ativa, o manipulador aparece no centro da seleção:
- Mover: setas (um eixo), quadrados (um plano) e a bola central (livre, no plano da vista).
- Rotacionar: anéis de cada eixo, o anel branco (gira em torno da direção da vista) e o interior (trackball).
- Escalar: eixos com caixas, planos, bola central e anel externo (uniforme).
Ctrl encaixa enquanto arrasta. Shift + arrastar uma seta ou caixa usa o plano dela. Durante o arraste só a alça ativa aparece, com o ângulo ou a distância.
O manipulador fica no ponto de pivô e usa a orientação escolhida no cabeçalho (veja Ponto de pivô e orientações). O tamanho fica em Preferências > Viewport > Tamanho do gizmo.
@see transform pivot preferences

## Ponto de pivô e orientações {#pivot}
@tags pivo pivô centro origem individual mediano caixa delimitadora cursor ativo orientação global local normal gimbal vista pai eixos só localizações
O ponto de pivô é o centro das rotações e escalas. Escolha no botão ao lado da orientação, no cabeçalho da vista, ou com {key:PIVOT_MENU} (menu no mouse):
| Pivô | Gira e escala em torno de |
|---|---|
| Centro da caixa delimitadora | O centro da caixa que envolve a seleção. |
| Cursor 3D | O cursor 3D. |
| Origens individuais | A origem de cada objeto; no Modo Edição, o centro de cada ilha de faces (ou de arestas) selecionadas; nos ossos, a cabeça de cada um. |
| Ponto mediano | A média dos elementos selecionados (o padrão). |
| Elemento ativo | O objeto, osso ou elemento ativo (no Modo Edição, o último clicado). |
"Só localizações" (no Modo Objeto e no Pose) faz rotações e escalas moverem só as posições: objetos e ossos mantêm a rotação e a escala.
A orientação escolhe os eixos dos manipuladores e de {key:MODAL_AXIS_X} / {key:MODAL_AXIS_Y} / {key:MODAL_AXIS_Z}. Escolha no menu do cabeçalho ou com {key:ORIENT_MENU}:
| Orientação | Eixos |
|---|---|
| Global | Os do mundo. |
| Local | Os do objeto ativo; com vários objetos (ou ossos no Pose), cada um usa os próprios. |
| Normal | No Modo Edição, os da seleção (normal da face, direção da aresta); nos ossos, a direção deles; no Modo Objeto, os do objeto ativo. Com Origens individuais, cada ilha usa a própria normal. |
| Gimbal | Os eixos da rotação Euler XYZ do objeto (girar em um não mexe nos outros ângulos). |
| Vista | Direita, cima e para quem olha. |
| Cursor | A rotação do cursor 3D. |
| Pai | Os do pai do objeto (ou do osso ativo); sem pai, os do mundo. |
O Editor de UV tem o próprio pivô no cabeçalho: caixa delimitadora (padrão), ponto mediano ou origens individuais (cada ilha de UV).
@see transform manipulators cursor3d

## Pivô separado da origem (estilo Maya) {#pivot-maya}
@tags pivo pivô maya center pivot centralizar assar bake insert origem rotação escala separado axis cinema 4d
Cada objeto pode ter um pivô de rotação e um pivô de escala separados da origem, como o rotatePivot e o scalePivot do Maya. Sem pivô (o padrão), tudo funciona como antes.
- **Objeto > Pivô > Centralizar pivô** põe os dois pivôs no centro da caixa da geometria. A origem, a malha e os valores de posição, rotação e escala não mudam (diferente de Definir origem, que move a origem).
- Com um objeto só (pivô Ponto mediano, Caixa ou Elemento ativo) ou com Origens individuais, {key:ROTATE} gira em torno do pivô de rotação e {key:SCALE} escala a partir do pivô de escala; a origem não se move. Com o pivô Cursor 3D, gira em torno do cursor como sempre.
- **Afetar só os pivôs** (no mesmo menu): {key:GRAB} e o manipulador movem os pivôs para onde você soltar, e o objeto volta ao lugar. Liga um ou outro: ligar este desliga "Afetar só as origens".
- **Assar pivô** passa as compensações do pivô para a posição do objeto; **Zerar pivô** volta os pivôs para a origem. Nos dois, o objeto não se move.
- Aplicar transformação e Definir origem num objeto com pivô deixam os pivôs no mesmo lugar do mundo.
Os pivôs são gravados no .tlend num bloco opcional no fim do arquivo, só quando algum objeto tem pivô: um Tlender mais antigo abre o resto do arquivo e ignora os pivôs.
@see pivot transform

## Histórico de construção (estilo Maya) {#construction-history}
@tags histórico construção maya inputs polycylinder parametrico paramétrico nós refazer raio delete history excluir cinema 4d
Com o histórico de construção, uma malha guarda como foi feita e os parâmetros continuam editáveis, como o INPUTS do Maya. Desligado por padrão: nada muda até você ligar.
- **Objeto > Histórico de construção > Gravar histórico de construção** liga a gravação. A partir daí, cada primitiva nova (Adicionar > Malha) ganha o nó gerador (polyCylinder1, polyCube1...) e as operações do Modo Edição feitas nela (Bevel, Inset, Extrudar ao longo das normais, Loop Cut, Subdividir, Furar, Triangular e as outras do Modo Edição, menos Faca e Rasgar) viram nós (polyBevel1, polyExtrudeFace1...). Mover vértices com G / R / S vira um nó polyTweak.
- **Nós do histórico...** abre a janela com os nós do objeto ativo. Mudar o raio, a altura, os segmentos do gerador ou o ajuste de um nó (largura do Bevel, espessura do Inset, distância do Extrudar) refaz a malha inteira: as operações seguintes acompanham a forma nova. Cada mudança é um passo de desfazer.
- **Excluir nó** tira um nó e refaz o resto. Se um nó depois dele deixa de caber (o número de vértices muda, por exemplo ao mudar os segmentos com operações depois), a mudança é recusada e nada muda.
- Uma operação que não entra no histórico e muda a topologia (Faca, Unir, apagar...) para o histórico: os nós ficam só para consulta. Malha com shape keys ou grupos de vértices não é refeita (eles se perderiam).
- **Excluir histórico** (Objeto > Excluir histórico) tira o histórico de construção e aplica os modificadores; a malha fica como está.
O histórico é gravado no .tlend num bloco opcional no fim do arquivo, só quando alguma malha tem um: um Tlender mais antigo abre a malha como ela está.
@see pivot-maya

## Cursor 3D {#cursor3d}
@tags cursor encaixar snap shift s origem
O cursor 3D (o anel vermelho e branco) marca onde os objetos novos nascem.
- Shift + clique direito coloca o cursor na superfície sob o mouse, girado como a vista (a orientação Cursor usa essa rotação).
- {key:SNAP_MENU} abre o menu Encaixar: cursor para a seleção, para o ativo ou para a origem; seleção para o cursor (com ou sem manter o deslocamento).
- {key:CURSOR_RESET} volta o cursor para a origem e enquadra tudo.
No Modo Edição, {key:ADD_MENU} adiciona a primitiva dentro da malha editada, no cursor.
@see add-objects

## Sombreamento da viewport {#viewport-shading}
@tags solido renderizado aramado wireframe previa material matcap estudio plana cavidade sombra contorno raio x cor fundo hdri pie
Os quatro botões no canto direito do cabeçalho da vista escolhem o sombreamento, como no Blender (cada vista 3D tem o seu):
| Modo | O que mostra |
|---|---|
| Aramado | Só as arestas. Com raio X (padrão) nada esconde as arestas de trás. |
| Sólido | As malhas com a iluminação de estúdio, um MatCap ou plana, sem materiais. |
| Prévia do material | O resultado da saída de cada material, como no render (misturas de shaders, texturas procedurais e de imagem, emissão, vidro, transparência pontilhada, mapa normal e relevo: o mesmo programa de nodes, por pixel na GPU) com a luz de um HDRI, rasterizado: rápido, sem path tracing. Na primeira vez os materiais compilam em segundo plano (alguns segundos) e as cores simples aparecem até lá. |
| Renderizado | O renderizador de verdade, refinando enquanto você para de mexer. |
- {key:SHADING_PIE} abre o pie de sombreamento no mouse: arraste até um item e solte a tecla, ou clique. Os itens: os quatro modos, alternar raio X e alternar sobreposições.
- {key:SHADING_WIRE_TOGGLE} alterna entre o aramado e o sombreamento de antes.
- {key:XRAY} liga o raio X do modo atual (o Aramado tem o seu).
A seta à direita dos botões abre as opções do modo:
- Iluminação (Sólido): Estúdio (cinco luzes fixas na câmera, com realce especular pelo metálico e a rugosidade dos materiais), MatCap (uma esfera pintada lida pela normal na tela; Inverter espelha) ou Plana (só a cor). As miniaturas escolhem a luz ou o MatCap.
- Cor (Sólido): Material (a cor base de cada slot), Objeto, Atributo (o primeiro atributo de cor da malha, o que as simulações gravam; branco sem nenhum), Única, Aleatória (do nome do objeto), Textura e Grade UV.
- Textura (Sólido): Alfa da imagem como no Blender — Recorte (não desenha abaixo do Limiar, 0,1), Pontilhado ou Nenhum (opaca) — e Canal: no lugar da imagem, o que chega a uma entrada do shader principal, lido da árvore de nodes (Cor base, Metálico, Rugosidade, Normal, Emissão, Alfa, AO, Especular, Transmissão, Revestimento, Subsuperfície, Altura), com texturas, procedurais e misturas; dados (metálico, rugosidade) aparecem sem a curva de cor.
- Fundo: Tema, Mundo (a cor do mundo) ou Viewport (uma cor própria).
- Opções: culling de faces de trás, raio X com opacidade, sombra (de uma luz direcional), cavidade (Mundo escurece os vãos, Tela usa a curvatura das normais, ou os dois), contorno dos objetos (com a cor) e realce especular.
- Profundidade de campo (Sólido): olhando pela câmera, o desfoque dela, o mesmo do render final.
- Prévia do material: o HDRI (Floresta, Estúdio, Cidade, Pátio, Interior, Noite, Nascer e Pôr do sol), rotação, força, opacidade do mundo atrás dos objetos e desfoque.
- Prévia do material > Mundo da cena: ilumina com o mundo da cena (aba Mundo) no lugar do HDRI (o mundo é avaliado numa grade e vira o gradiente e os lobos de luz da prévia). Materiais só de volume aparecem como volume.
> As opções de cada vista vão para o arquivo (.tlend) junto com a vista salva.
@see viewport-overlays viewport-gizmos rendered-viewport texture-view smooth-shading

## Sobreposições da viewport {#viewport-overlays}
@tags overlay sobreposicoes contorno outline selecao grade piso eixos estatisticas origens extras relacao aramado orientacao faces normais vinco seam
O botão com dois círculos liga e desliga todas as sobreposições ({key:OVERLAYS_TOGGLE}); a seta ao lado abre o popover, como o Viewport Overlays do Blender:
- Guias: piso, eixos X, Y e Z, informações de texto, estatísticas (objetos, vértices, arestas, faces e triângulos; no Modo Edição, os selecionados da malha) e o cursor 3D.
- Objetos: extras (câmeras, luzes e empties), linhas de relação, contorno da seleção e origens (dos selecionados ou de todos).
- Contorno da seleção: os objetos selecionados ganham um contorno laranja em volta da silhueta (o ativo mais claro), desenhado em espaço de tela e mais transparente onde outro objeto está na frente. A lista escolhe Só contorno (padrão), Arestas (todas as arestas do objeto, o jeito antigo) ou os dois. A largura fica em Preferências > Viewport > Largura do contorno.
- Geometria: aramado por cima do sombreamento (com limiar: abaixo de 1 esconde as arestas entre faces quase planas, o que também vale no sombreamento Aramado; e opacidade), esmaecer geometria inativa (Modo Edição) e orientação das faces (as vistas por trás em vermelho).
- Ossos e Modo Pose: as opções das sobreposições de ossos.
- Modo Edição da malha: faces e centros, as marcas das arestas (seams, vivas, vinco e peso do bevel, nas cores do Blender) e as normais de vértice, de canto e de face com o tamanho.
Com as sobreposições desligadas a vista mostra só o sombreamento (nem os ossos nem a malha do Modo Edição), como no Blender. Na viewport renderizada as sobreposições ficam por cima da imagem e somem atrás das superfícies.
@see viewport-shading viewport-gizmos bone-overlays edit-mode

## Gizmos da viewport {#viewport-gizmos}
@tags gizmo manipulador navegacao mover rotacionar escalar luz camera lente tamanho
O botão com os eixos liga e desliga todos os gizmos; a seta abre o popover:
- Navegar: o gizmo de navegação e os botões de zoom, deslocar, câmera e perspectiva.
- Ferramentas ativas: o manipulador da ferramenta Mover, Rotacionar, Escalar ou Transformar.
- Objeto ativo: os gizmos da luz e da câmera ativas. Tamanho da luz: arraste o anel amarelo em volta da luz (o raio da pontual e do holofote, o tamanho da de área). Lente: arraste o losango acima do quadro da câmera (a distância focal). Ctrl arredonda, clique direito ou Esc cancela.
- Gizmos de objeto: Mover, Rotacionar e Escalar mostram o manipulador mesmo com a ferramenta Selecionar.
@see viewport-overlays manipulators

## A câmera {#camera-view}
@tags camera lente distancia focal enquadrar vista sensor deslocamento ortografica panoramica olho de peixe equirretangular recorte passepartout guias tercos aurea areas seguras
- {key:VIEW_CAMERA} olha pela câmera da cena (com a rolagem, o deslocamento e a projeção dela); a borda do quadro seleciona a câmera.
- Olhando pela câmera, a roda do mouse (e Ctrl + botão do meio arrastando) aproxima ou afasta o quadro sem sair da câmera e sem mexer nela, e Shift + botão do meio move o quadro na vista; {key:VIEW_ALL} faz o quadro caber de novo. Orbitar sai da câmera, como no Blender.
- {key:CAMERA_TO_VIEW} coloca a câmera na vista atual.
- A Navegação em primeira pessoa dentro da câmera move a câmera.
Nas Propriedades (aba Dados da câmera), como no Blender:
- Lente: Tipo (Perspectiva, Ortográfica, Panorâmica), distância focal em mm ou campo de visão, escala ortográfica, Deslocamento X/Y e o Recorte (início e fim: o que fica fora não aparece para a câmera).
- Panorâmica: Equirretangular (com o intervalo de latitude e longitude), Olho de peixe equidistante, Olho de peixe equissólido e Bola espelhada, iguais às do Cycles.
- Câmera: as predefinições de sensores e câmeras do Blender (Full frame, APS-C, Super 35, Alexa, RED...), o Ajuste do sensor (Automático, Horizontal, Vertical) e o tamanho.
- Exibição na viewport: tamanho, limites, nome, passepartout (opacidade), áreas seguras e as guias de composição (terços, proporção áurea, triângulos áureos e harmônicos, centro, diagonais).
| Onde | O que liga |
|---|---|
| Sobreposições > Câmera | guias, áreas seguras e nome; plano de foco e limites |
| Gizmos > Câmera > Foco | arrastar o foco na vista |
O render usa a câmera da cena; sem câmera, adicione uma com {key:ADD_MENU} > Câmera.
@see camera-dof render-settings walk

## Profundidade de campo {#camera-dof}
@tags dof foco desfoque bokeh abertura fstop f-stop laminas anamorfico plano de foco roxo conta-gotas hiperfocal circulo de confusao
Ligue Profundidade de campo nas Propriedades da câmera (o cabeçalho do painel):
- Objeto de foco: a câmera foca na distância dele ao longo do eixo; sem objeto, a Distância do foco.
- O conta-gotas ao lado da distância: clique numa superfície da vista e ela fica em foco. O do objeto escolhe o objeto de foco.
- F-stop: quanto menor, mais desfocado (a abertura é a lente / (2 × f-stop), como no Cycles).
- Lâminas e Rotação: o formato do bokeh (0 = redondo); Proporção acima de 1: bokeh oval de lente anamórfica.
- O painel mostra o intervalo nítido (de onde até onde o desfoque fica abaixo do Círculo de confusão; 0,03 mm no full frame).
Na viewport, a câmera selecionada (ou a da vista da câmera) mostra o plano de foco roxo e translúcido na distância do foco: ele corta os objetos onde a imagem fica nítida. Os limites perto e longe da profundidade de campo aparecem em lilás.
- Arraste a bolinha roxa (no eixo da câmera) para mover o foco; Ctrl anda de 0,1 m, Shift é fino, botão direito ou Esc cancela.
- Sobreposições > Câmera liga e desliga o plano e os limites; Gizmos > Câmera > Foco, a bolinha.
- A viewport renderizada mostra o desfoque ao olhar pela câmera.
- A vista Sólido mostra o mesmo desfoque olhando pela câmera com a opção Profundidade de campo (popover do sombreamento), e a Prévia do material sempre: calculado na GPU pelo círculo de confusão da câmera, em meia resolução e composto com a imagem nítida (sem raio X).
> O desfoque é o mesmo do Cycles na CPU e na GPU, também nas câmeras ortográfica e panorâmica.
@see camera-view rendered-viewport

# Objetos e modelagem {#modeling}
Como criar objetos, organizar a cena e editar malhas.

## Adicionar e organizar objetos {#add-objects}
@tags adicionar primitiva cubo esfera duplicar excluir ocultar renomear
{key:ADD_MENU} abre o menu Adicionar, com busca (é só digitar): malhas (plano, cubo, esfera UV, icoesfera, cilindro, cone e toro), curvas, câmera, luzes, armature, empty e lattice (a gaiola do modificador Lattice). Tudo nasce no cursor 3D.
| Atalho | Ação |
|---|---|
| {key:DUPLICATE} | Duplica e já começa a mover. |
| {key:DELETE} | Exclui a seleção. |
| {key:HIDE} / {key:UNHIDE} | Oculta a seleção / mostra tudo de novo. |
| {key:RENAME} | Renomeia o item ativo (objeto, osso ou node) num campo junto ao mouse. |
Nomes repetidos ganham .001, .002..., como no Blender.
@see outliner parenting cursor3d curves

## Outliner {#outliner}
@tags arvore lista hierarquia colecao visibilidade busca filtro isolar duplicar renomear
O Outliner lista as coleções e, dentro delas, os objetos em árvore: os filhos ficam dentro do pai e os ossos dentro da armature.
- Cabeçalho: o campo Buscar (Ctrl+F) mostra só o que tem as palavras no nome (as coleções e os pais dos achados abrem sozinhos); o funil abre o filtro; o botão ao lado cria uma coleção nova dentro da coleção ativa.
- Filtro: as colunas de restrição que aparecem (Excluir da camada, Selecionável, Ocultar na viewport, Desativar nas viewports, Desativar no render), os filhos dos objetos, os ossos e os tipos de objeto (malhas, armatures, empties, luzes, câmeras, outros). Cada Outliner tem o seu.
- Clique seleciona (numa coleção, ela vira a coleção ativa, onde os objetos novos entram), Ctrl+clique soma ou tira, Shift+clique seleciona os objetos entre o último clicado (ou o ativo) e este, inclusive os ocultos e os desativados; Ctrl+Shift+clique soma o intervalo à seleção.
- Duplo clique ou {key:RENAME} renomeia (objetos, ossos e coleções).
- Colunas: clique liga ou desliga; Ctrl+clique isola (só aquela coleção, os pais e os filhos ficam; de novo, tudo volta); Shift+clique aplica também aos filhos. No olho de um objeto, Ctrl+clique isola o objeto. Apertar uma coluna e arrastar sobre as outras linhas dá a todas o mesmo estado (o drag toggle do Blender).
- Shift+clique na seta de uma coleção abre ou fecha tudo dentro dela.
- Arrastar um objeto para outro define o pai; soltar numa coleção move o objeto para ela (com Ctrl, liga também a ela); soltar no espaço vazio limpa o pai. Se o objeto arrastado estiver selecionado, os outros selecionados vão junto. Arrastar uma coleção para outra a põe dentro dela (com as outras coleções selecionadas). Arrastar perto da borda rola a lista.
- Botão direito numa coleção: Nova coleção, Duplicar coleção (com cópias dos objetos), Duplicar ligada (os mesmos objetos), Renomear, Excluir, Excluir hierarquia, Selecionar/Desmarcar objetos, Expandir/Recolher tudo, Instanciar na cena, Definir cor, Visibilidade (isolar, mostrar ou ocultar com os filhos, render) e Excluir da camada.
- Botão direito num objeto: Selecionar, Selecionar hierarquia, Desmarcar, Duplicar, Duplicar ligado, Copiar, Colar, Renomear, Excluir, Excluir hierarquia, Ocultar/Mostrar, Isolar, Mover para coleção, Ligar à coleção e Marcar como asset. No espaço vazio: Nova coleção, Colar, Mostrar tudo e Expandir/Recolher tudo.
- Com o mouse sobre ele: {key:OUTLINER_SELECT_ALL} seleciona tudo, {key:OUTLINER_DESELECT_ALL} desmarca, {key:OUTLINER_DELETE} exclui os objetos e as coleções selecionados (os objetos de uma coleção excluída vão para a coleção de cima) e {key:OUTLINER_COLL_NEW} cria uma coleção.
- {key:OUTLINER_HIDE} oculta os selecionados e {key:OUTLINER_UNHIDE} reexibe tudo; {key:OUTLINER_SHOW_ACTIVE} rola até o objeto ativo e {key:OUTLINER_SHOW_ALL} volta ao topo. Tudo tem desfazer.
- Seleção por caixa: arraste no espaço vazio abaixo das linhas, ou aperte {key:OUTLINER_BOX_SELECT} e arraste em qualquer lugar da lista (botão direito ou Esc cancela). Pega objetos e coleções; Shift soma, Ctrl tira, sem tecla substitui a seleção.
@see parenting properties collections

## Coleções {#collections}
@tags colecao collection grupo camada view layer excluir instancia instance collection mover ligar cor
As coleções agrupam objetos como no Blender: uma árvore que começa na Scene Collection, com coleções dentro de coleções. Um objeto pode estar em várias ao mesmo tempo; um objeto em nenhuma fica na Scene Collection.
| Atalho | Ação |
|---|---|
| {key:COLL_MOVE} | Move os objetos selecionados para uma coleção (ou para uma nova). No Modo Edição, M continua sendo Mesclar. |
| {key:COLL_LINK} | Liga os selecionados também a uma coleção, sem tirar das outras. |
| {key:COLL_NEW} | Cria uma coleção nova com os selecionados. |
- Visibilidade (no Outliner): excluir da camada tira a coleção da cena inteira (nada aparece nem renderiza); esconder vale só na viewport; desativar no render tira só do render; não selecionável impede o clique. Valem para as coleções de dentro.
- Propriedades > Objeto > Coleções: as coleções do objeto, + para ligar a outra e X para tirar de uma.
- Instância de coleção: Adicionar > Instância de coleção cria um empty que mostra e renderiza os objetos de uma coleção (Blender: Instancing > Collection). Em qualquer empty: Propriedades > Objeto > Instanciamento, com o Deslocamento da instância (o ponto da coleção que fica na origem do empty). Uma coleção dentro de outra instanciada também aparece (até 8 níveis).
- As partículas e o hair podem espalhar os objetos de uma coleção (Propriedades > Partículas > Render > Coleção; hair > Objetos espalhados > Coleção).
- O .blend importa e exporta a árvore (cores, visibilidade, instâncias) nas 6 versões; o .tlend guarda tudo desde a v40 (arquivos antigos abrem com tudo na Collection).
@see outliner particles hair

## Propriedades {#properties}
@tags abas render cena objeto modificadores dados osso material
O editor Propriedades mostra os ajustes em abas na coluna de ícones à esquerda: Render e Cena em cima; depois Objeto, Modificadores, Dados (malha, câmera, luz, armature ou empty), Osso, Restrições de osso e Material. As abas que o objeto ativo não usa não aparecem.
- Campos numéricos: um clique digita o valor; apertar e arrastar muda o valor. Durante o arraste o cursor some e fica parado (nunca bate na borda da tela), o campo fica mais escuro e, ao soltar, o cursor volta onde estava.
- Campos verdes são animados; amarelos têm keyframe no quadro atual.
- O caminho no topo ("Cube > Dados") mostra o que está sendo editado.
- Com o mouse sobre o editor, {key:PROPS_TAB_NEXT} e {key:PROPS_TAB_PREV} passam para a próxima aba ou a anterior.
- Na aba Modificadores, "Adicionar modificador" abre o menu do Blender agrupado por tipo (Editar, Gerar, Deformar, Normais, Física), com busca ao digitar.
@see keyframes bone-constraints render-settings

## Modo Edição {#edit-mode}
@tags editar vertice aresta face extrudar malha tab modelagem
{key:TOGGLE_EDIT} entra e sai do Modo Edição da malha ativa.
| Atalho | Ação |
|---|---|
| {key:SELECT_VERTEX} / {key:SELECT_EDGE} / {key:SELECT_FACE} | Seleção por vértice, aresta ou face. |
| {key:EXTRUDE} | Extrudar a seleção (e mover): faces como região, arestas viram faces, vértices viram arestas soltas. |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Transformar a seleção. |
| {key:ADD_MENU} | Adicionar uma primitiva dentro desta malha. |
| {key:EDGE_MENU} | Menu Aresta: marcar e limpar seams e arestas vivas. |
| {key:UV_MENU} | Menu UV: desembrulhar e projeções. |
| {key:SELECT_LINKED_PICK} / {key:DESELECT_LINKED_PICK} | Seleciona (ou desmarca) a parte ligada sob o mouse; as seams separam as partes. |
| {key:SELECT_LINKED} | Seleciona tudo o que está ligado à seleção. |
As malhas aceitam n-gons. Os grupos de vértices recebem os vértices selecionados pelo painel Dados > Grupos de vértices.
@see mesh-tools uv-unwrap vertex-groups smooth-shading loop-select

## Editar vários objetos {#multi-edit}
@tags varios objetos multiobjeto multi edicao tab selecionados juntos varias malhas curvas armatures
Com várias malhas selecionadas (ou curvas, ou armatures), {key:TOGGLE_EDIT} põe todas no Modo Edição, como no Blender 2.8+. O objeto ativo continua sendo o ativo; os outros entram junto e mostram o overlay de edição.
- Clicar seleciona o elemento mais perto em qualquer um dos objetos (ele vira o ativo); um clique sem Shift limpa a seleção dos outros. A caixa, {key:SELECT_ALL}, {key:SELECT_LINKED} e os loops valem em todos.
- {key:GRAB} / {key:ROTATE} / {key:SCALE} e os manipuladores transformam a seleção de todos em volta de um pivô só (Origens individuais: cada ilha no próprio centro).
- {key:EXTRUDE}, {key:EDIT_DUPLICATE}, {key:DELETE}, Bevel, Inset, Mesclar, Desembrulhar UV, seams, sombreamento e os operadores da hard surface rodam em cada objeto que tem seleção; Loop Cut, Faca e Poly Build trabalham no objeto sob o mouse.
- Um {key:UNDO} desfaz a operação em todos; a barra de status soma as contagens das malhas; sair do modo tira todos.
- Uma malha usada por dois objetos (Duplicar ligado) entra uma vez.
@see edit-mode mesh-tools hide-isolate

## Ocultar e isolar {#hide-isolate}
@tags ocultar mostrar reexibir esconder isolar vista local local view numpad barra h alt shift
Os jeitos do Blender de olhar uma parte sozinha:
| Atalho | Onde | O que faz |
|---|---|---|
| {key:LOCAL_VIEW} | Qualquer modo | Vista local: só os objetos selecionados (no Modo Edição, os que estão nele) nesta vista 3D, enquadrados. De novo: tudo volta e a vista também. Só esta vista muda. |
| {key:EDIT_HIDE} / {key:EDIT_HIDE_UNSELECTED} / {key:EDIT_REVEAL} | Modo Edição | Oculta a seleção / o resto / mostra tudo (selecionado): vértices, arestas e faces de malhas, pontos de curvas e ossos, em todos os objetos do modo. |
| {key:HIDE} / {key:HIDE_UNSELECTED} / {key:UNHIDE} | Modo Objeto | Oculta os objetos selecionados / os outros / mostra todos. |
| {key:POSE_HIDE} / {key:POSE_HIDE_OTHERS} / {key:POSE_UNHIDE} | Modo Pose | Os ossos. |
| {key:SCULPT_HIDE_FSET} / {key:SCULPT_ISOLATE_FSET} | Sculpt | Ocultar ou isolar o face set. |
- O que está oculto no Modo Edição não aparece nem é selecionado; as operações não mexem nele. O Modo Objeto mostra a malha inteira. O ocultar fica salvo no arquivo e no desfazer, e as faces ocultas são as mesmas do Sculpt (como no Blender).
- No Outliner, Ctrl+clique no olho isola uma coleção ou um objeto; no Graph Editor, Shift+H isola as curvas; no Editor de luzes, Solo isola luzes.
- Também em Exibir > Vista local e nos menus Objeto / Malha / Curva / Armature > Mostrar/Ocultar.
@see multi-edit outliner sculpt-mask

## Ferramentas do Modo Edição {#mesh-tools}
@tags barra de ferramentas ferramenta ativa manipulador gizmo alca extrudar regiao normais individual cursor inset bevel loop cut corte deslocado faca bisseção poly build spin girar suavizar aleatorizar deslizar arestas vertice encolher inflar empurrar puxar cisalhar esfera rasgar rip edge estender vertices
No Modo Edição de uma malha, em qualquer aba (Layout, UV Editing, Hard Surface...), a barra de ferramentas da vista 3D ganha, abaixo de Selecionar / Mover / Rotacionar / Escalar / Transformar, as ferramentas de modelagem do Blender. A ferramenta escolhida fica ativa e mostra o seu manipulador na tela, como no Blender: arrastar o manipulador faz a operação com prévia ao vivo, e soltar o botão confirma (o painel Ajustar última operação continua valendo). Clicar ou arrastar fora do manipulador seleciona.
- Botões com um triângulo no canto guardam um grupo (Extrudar, Loop Cut, Faca, Suavizar, Deslizar, Encolher, Cisalhar, Rasgar): botão direito, ou segurar o botão, mostra as outras ferramentas do grupo. Os ajustes da ferramenta ativa ficam numa faixa no alto da vista.
- As categorias da barra (Selecionar, Transformar, Extrudar e criar, Cortar, Arestas e bordas, Deformar, Limpar e juntar; no Modo Objeto, as de Modelagem) ficam lado a lado em colunas, 3 por padrão. Cada categoria tem uma alça (um traço) no alto: arraste-a para outro lugar da coluna ou para o lado de uma coluna (abre uma coluna nova), e uma linha mostra onde ela vai cair, como no encaixe das áreas. Botão direito na alça escolhe 1 a 4 colunas ou volta ao padrão. O arranjo fica nas preferências.
| Ferramenta | Manipulador | Como usar |
|---|---|---|
| Extrudar região | Um + na normal (ou três em X/Y/Z) | Arraste o +: extruda e move ao longo dele. Vértices viram arestas, arestas viram faces. |
| Extrudar ao longo das normais / individual | Alça na normal | Arraste a alça: extruda e empurra pelas normais (cada face por si no individual). |
| Extrudar até o cursor | — | Clique: a seleção é extrudada até o mouse (sem seleção: um vértice novo). Também Ctrl+botão direito. |
| Inset de faces | Anel em volta da seleção | Arraste o anel. |
| Bevel | Alça na normal | Arraste a alça; a roda muda os segmentos. |
| Loop Cut / Corte de loop deslocado | O anel sob o mouse | Clique e arraste para cortar e deslizar; o deslocado: arraste para abrir um loop de cada lado das arestas selecionadas. |
| Faca / Bisseção | — | Faca: cliques; Bisseção: arraste uma linha (corta as faces selecionadas pelo plano dela). |
| Poly Build | O elemento sob o mouse | Arraste um vértice (move) ou uma aresta (extruda); Ctrl+clique cria faces e vértices; Shift+clique apaga. |
| Girar (Spin) | Disco no cursor 3D com dois + | Arraste um +: o ângulo segue o mouse em volta do cursor (Ctrl: de 5 em 5°). Passos e eixos na faixa da ferramenta. |
| Suavizar / Aleatorizar | Alça na normal | Arraste para a direita. |
| Deslizar arestas / vértice | Alça / anel | Arraste: as arestas deslizam nas faces vizinhas; o vértice, na aresta para onde o mouse vai. |
| Encolher-inflar / Empurrar-puxar | Alça na normal | Pelas normais; ou na direção do centro da seleção. |
| Cisalhar / Para esfera | Quatro barras / — | Arraste uma barra (cisalha na vista); Para esfera: arraste para a direita. |
| Rasgar região / aresta | Anel | Arraste: as faces do lado do mouse se soltam; ou os vértices se estendem pela aresta mais próxima ({key:MESH_RIP_EDGE}). |
- {key:EXTRUDE} segue o modo de seleção, como no Blender: no modo vértice, um vértice (ou vértices sem aresta entre eles) vira uma aresta solta; com arestas e faces, as faces extrudam juntas como região, as arestas fora delas viram faces e os vértices soltos viram arestas. Extrudar uma folha inteira (sem bordas com faces não selecionadas) fecha uma casca: a original fica, invertida.
- A aba Hard Surface continua com a coluna de extras ao lado (Bridge, Preenchimento em grade, Poke, Subdividir, Crease, LoopTools, Mesclar...).
- As barras da esquerda (a comum, a do Modo Edição, a dos extras de modelagem, a do Sculpt e a da Retopologia) ficam lado a lado e separadas, com os grupos de ferramentas divididos por uma linha fina; uma barra mais alta que a vista rola com a roda do mouse. {key:TOOLBAR} esconde as barras.
@see edit-mode hard-surface merge

## Selecionar loops {#loop-select}
@tags edge loop ring anel laco alt clique selecionar loops borda regiao face loop polo
Como no Blender, no Modo Edição:
| Atalho | Ação |
|---|---|
| Alt+clique | Seleciona o edge loop da aresta sob o mouse (no modo face, o loop de faces). |
| Shift+Alt+clique | Soma o loop; num loop já selecionado, tira. |
| Ctrl+Alt+clique | Seleciona o edge ring (as arestas paralelas através dos quads). |
| Shift+Ctrl+Alt+clique | Soma ou tira o ring. |
- O loop atravessa vértices de 4 arestas e para nos polos (3, 5 ou mais arestas), em n-gons e em triângulos; numa borda, segue a borda até os cantos. Clicar de novo numa aresta de borda com o loop todo selecionado seleciona a borda inteira (e o próximo clique volta ao lado). A aresta de um n-gon (a tampa de um cilindro) seleciona o contorno dele.
- O ring atravessa só quads e para nas bordas e nos n-gons.
- Com Emular mouse de 3 botões nas Preferências, Alt+clique navega: o loop vai para o duplo clique (Shift soma, Alt tira, Ctrl é o ring), como no Blender.
- Malha > Selecionar loops (e Editar, e o menu de contexto): Edge loops e Edge rings (das arestas selecionadas), Selecionar a região dentro do loop (as faces cercadas pelas arestas selecionadas, o lado menor) e Selecionar o loop da borda (as arestas em volta das faces selecionadas; no modo face passa para o modo aresta).
> A seleção do Tlender fica nos vértices: um ring no modo aresta mostra também as arestas que ligam as arestas do ring.
@see edit-mode

## Sombreamento suave {#smooth-shading}
@tags shade smooth flat facetado suave automatico angulo aresta viva sharp normais auto smooth
O sombreamento suave é de cada face da malha, como no Blender: uma face suave interpola as normais dos cantos (a malha parece lisa), uma face plana mostra a própria normal. Vale na viewport (Sólido, raio X, Textura, Pintura de pesos, Modo Edição, malha deformada pela armature) e no render.
| Comando | Onde | O que faz |
|---|---|---|
| Sombreamento suave / plano | Objeto (e o menu de contexto) | Todas as faces dos objetos selecionados. |
| Sombreamento suave automático | Objeto | Faces suaves, mas as arestas entre faces mais afastadas que o ângulo (30° como no Blender) ficam vivas, também enquanto a malha se move. |
| Sombreamento suave por ângulo | Objeto, Face | Faces suaves e as arestas acima do ângulo marcadas como vivas (de uma vez). |
| Sombreamento suave / plano | Modo Edição > Malha > Face | Só as faces selecionadas. |
| Marcar / Limpar aresta viva | {key:EDGE_MENU} (Aresta) | A suavização não atravessa a aresta. |
- Em Propriedades > Objeto > Exibição na viewport: Sombreamento (Facetado, Suave ou Misto), Suave automático e o ângulo.
- Normais como as do Blender: cada canto suave recebe a média das faces suaves em volta do vértice, pesadas pelo ângulo do canto, separadas por faces planas e arestas vivas. Uma aresta viva sozinha no meio de uma região suave não muda nada; precisa fechar um caminho.
- No render, a luz que chega por baixo do triângulo plano perto do terminador ainda ilumina a face suave e o raio de sombra sai da superfície lisa (o Shadow Terminator Geometry Offset do Cycles): o terminador sai liso, sem degraus escuros.
- Importar: o .blend traz as faces suaves, as arestas vivas e o Auto Smooth (da malha no 4.0, do modificador Smooth by Angle no 4.1+); FBX, glTF, OBJ e PLY decidem face por face pelas normais do arquivo.
> Arquivos .tlend antigos abrem com todas as faces do objeto suave como suaves.
@see edit-mode viewport-shading weighted-normal

## Weighted Normal {#weighted-normal}
@tags weighted normal normais ponderadas hard surface chanfro bevel modificador area angulo face strength forca
O modificador Weighted Normal do Blender, para modelagem hard surface: cada canto recebe uma normal feita das faces em volta do vértice, pesadas pela área (e/ou pelo ângulo do canto). As faces grandes ficam planas e os chanfros estreitos ficam suaves, sem as manchas do sombreamento suave comum.
- Objeto > Weighted Normal (logo abaixo de Sombreamento suave, também no menu de contexto) liga ou desliga nos objetos selecionados, com os padrões do Blender. Os ajustes ficam em Propriedades > Modificadores > WeightedNormal; Objeto > Exibição na viewport também tem a caixa.
| Ajuste | O que faz |
|---|---|
| Modo de peso | Área da face, Ângulo do canto, ou Área da face e ângulo. |
| Peso | 50: média simples pelo valor; acima, os maiores valores dominam (100: só a maior face); abaixo, o contrário. |
| Limiar | Valores mais próximos que isso contam como iguais (o mesmo peso). |
| Manter arestas vivas | As arestas vivas e as faces planas continuam separando o sombreamento (pesos por fan). |
| Influência da face | Só as faces mais fortes em volta do vértice contam: Modo Edição > Malha > Face > Força da face (Fraca, Média, Forte). |
- Funciona com faces planas ou suaves (as normais valem para todos os cantos), na viewport, no Modo Edição, na malha deformada pela armature (calculado na CPU) e no render.
- .blend: importa e exporta o modificador (o 4.0 ganha o Auto Smooth que ele exige) e a força das faces.
> Fluxo comum: chanfre as arestas, Sombreamento suave automático e depois Weighted Normal.
@see smooth-shading edit-mode

## Shape keys {#shape-keys}
@tags shape key blend shape morph corretiva basis relativa absoluta chave forma expressao facial misturar propagar
Shape keys guardam formas alternativas da mesma malha (expressões, corretivas), como no Blender. A primeira chave (Basis) é a referência; no modo Relativo cada outra soma valor × peso do grupo × (chave − chave relativa).
| Comando | Onde | O que faz |
|---|---|---|
| + / − | Propriedades > Dados > Shape keys | O primeiro + cria a Basis; os seguintes, chaves com a forma da Basis (valor 1, como no Blender 5). |
| Valor, intervalo, grupo, Relativa a | Abaixo da lista | O valor fica dentro do intervalo; o grupo de vértices pesa a chave; Relativa a escolhe de onde ela é medida. |
| Nova da mistura, Duplicar, Espelhar, Tornar Basis, Aplicar à Basis, Aplicar / Apagar todas, Copiar de objetos | Seta da lista | Os operadores do Blender. |
| Travar a forma mostrada (alfinete) | Ao lado de Relativo | Mostra só a chave ativa (Shape Key Lock). |
| Misturar da shape key, Propagar | Modo Edição > Malha > Shape keys | Os vértices selecionados vão até outra chave, ou ficam onde estão em todas. |
- No Modo Edição você edita a chave ativa; ao sair, as chaves relativas a ela acompanham a mudança (se nenhum vértice foi criado). O cadeado de uma chave impede editá-la.
- Os valores são animáveis: {key:INSERT_KEY} com o mouse sobre o valor (ou o losango) cria a key no caminho do Blender key_blocks["nome"].value; o Dope Sheet tem o modo Editor de shape keys e o Graph Editor mostra as curvas.
- Drivers: botão direito no valor > Adicionar driver (a corretiva dirigida pela rotação de um osso é o caso típico); variáveis de outros drivers podem ler os valores.
- Desempenho: cada chave guarda só os vértices que muda; a mistura roda na GPU junto do skinning; desfazer não copia as chaves. Medido em 2 M de vértices com 50 chaves: mudar um valor custa 0,001 ms na CPU.
- Duplicar (Shift+D), copiar e colar geometria levam as chaves junto; o modo Absoluto interpola as chaves pelo Tempo de avaliação (Linear, Cardinal, B-Spline, Catmull-Rom).
@see edit-mode drivers dope-sheet skinning

## Curvas {#curves}
@tags curva spline bezier nurbs poly caminho circulo chanfro bevel extrusao tubo cabo afunilar taper perfil preencher converter
Objetos curva como os do Blender: splines Bézier, Poly e NURBS, avaliadas numa malha que aparece na viewport, no render, no clique e nos exportadores. {key:ADD_MENU} > Curva: Bézier, Círculo, Curva NURBS, Círculo NURBS e Caminho, com os padrões do Blender, no cursor 3D.
| Painel (Propriedades > Dados) | Ajustes |
|---|---|
| Forma | Dimensões 2D/3D, resolução de prévia e de render, preenchimento (2D: Nenhum, Atrás, Frente, Ambos; 3D: Cheio, Atrás, Frente, Metade), método de torção (Mínima, Tangente, Z para cima) e suavizar torção. |
| Geometria | Deslocamento, extrusão, objeto de afunilamento (modo Substituir, Multiplicar ou Somar) e mapear afunilamento. |
| Chanfro | Redondo (profundidade e resolução) ou Objeto (o perfil é outra curva), e preencher pontas. |
| Spline ativa | Tipo, cíclica, ordem e pontas (endpoint) da NURBS, resolução, suave, interpolação da inclinação e do raio. |
- O raio de cada ponto engrossa o chanfro e a inclinação gira o perfil em volta da curva ({key:CURVE_TILT} e {key:CLEAR_SCALE} no Modo Edição).
- Objeto > Converter: Converter em malha (a malha avaliada vira um objeto malha) e Converter em curva (as arestas soltas e as bordas das faces viram splines Poly).
- Rápido em cenas grandes: cada spline é avaliada numa thread e guardada; editar um ponto refaz só a spline dele e, se o número de vértices não muda, a malha é atualizada no lugar.
- Duplicar ({key:DUPLICATE}) copia os dados da curva.
- .tlend guarda as curvas; o .blend importa e exporta os objetos curva (Blender 4.0 a 5.3), com chanfro e afunilamento por objeto e os materiais; FBX, glTF, USD, Alembic, OBJ, PLY e STL exportam a malha avaliada, como o Blender.
> Perfil de chanfro personalizado (Profile) do Blender entra como Redondo; nós NURBS personalizados são recalculados.
@see curve-edit add-objects

## Editar curvas {#curve-edit}
@tags modo edicao curva alca handle vetor alinhada livre automatica extrudar subdividir segmento ciclica inclinacao raio tilt
{key:TOGGLE_EDIT} numa curva entra no Modo Edição dela: os pontos, as alças das Bézier (coloridas pelo tipo, como no Blender) e o polígono de controle das NURBS.
| Atalho | Ação |
|---|---|
| Clique / {key:SELECT_ALL} / caixa | Seleciona pontos e alças. |
| {key:SELECT_LINKED_PICK} / {key:SELECT_LINKED} | Seleciona a spline sob o mouse / as splines com algo selecionado ({key:DESELECT_LINKED_PICK} desmarca). |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Move, gira e escala os pontos (com as alças) e as alças sozinhas. |
| {key:EXTRUDE} | Estende a ponta selecionada com um ponto novo e já move. |
| Ctrl+clique direito | Ponto novo depois da ponta selecionada (ou uma spline nova). |
| {key:EDIT_DUPLICATE} | Duplica os pontos selecionados numa spline nova e já move. |
| {key:CURVE_HANDLE_MENU} | Tipo de alça: Automática, Vetor, Alinhada, Livre, Automática presa, alternar livre/alinhada. |
| {key:CURVE_CYCLIC} | Fecha ou abre a spline. |
| {key:CURVE_MAKE_SEGMENT} | Liga as pontas de duas splines (ou fecha uma). |
| {key:CURVE_TILT} / {key:CLEAR_SCALE} | Inclinação / raio dos pontos, arrastando (Ctrl encaixa). |
| {key:DELETE} | Excluir vértices ou segmentos. |
- Menus Curva, Pontos de controle e Segmentos: Subdividir, Inverter direção, Tipo de spline (converte entre Poly, Bézier e NURBS como o Blender), Suavizar, Mostrar alças e Mostrar normais.
@see curves edit-mode transform

## Grease Pencil {#grease-pencil}
@tags grease pencil lapis desenho 2d formas retangulo caixa circulo elipse linha reta polilinha poligono arco curva bezier tracos camadas quadros chave onion skin borracha caneta pressao balde preencher preenchimento colorir pintar area
Desenho 2D no espaço 3D, animado por quadros-chave de desenho (como o Grease Pencil do Blender).

**Para começar a desenhar** há dois caminhos:
- A **aba 2D Animation** (ao lado de Animation), como a do modelo 2D Animation do Blender: vista grande, Dope Sheet com as camadas embaixo, Outliner e Propriedades à direita. Ao entrar nela, um Grease Pencil ativo já vai para o Modo Desenho. Numa cena sem Grease Pencil, a vista mostra **Criar projeto 2D**: um clique monta, **na cena atual** (nada é apagado nem trocado e não pergunta se quer salvar), a câmera de frente "Camera 2D" (vira a câmera da cena), o fundo branco na vista (o mundo da cena fica como está), o objeto "Stroke" com as camadas "Fills" e "Lines", os materiais "Solid Stroke", "Red Stroke" e "Solid Fill", o Auto Key ligado e o Modo Desenho. Um {key:UNDO} desfaz tudo. Para começar do zero, **Animação 2D** na tela de abertura abre um arquivo novo igual ao modelo do Blender (sem cubo e com o mundo branco). Quem já tinha abas salvas ganha a aba nova sem perder as suas.
- Numa cena qualquer, {key:ADD_MENU} > Grease Pencil > Em branco cria o objeto "GPencil" no cursor 3D e ele continua no Modo Objeto (como no Blender). Clique no botão **Entrar no Modo Desenho**, embaixo na vista (ou {key:MODE_POSE_TOGGLE}, o botão direito, ou o seletor de modo). O {key:TOGGLE_EDIT} entra no **Modo Edição**, para selecionar traços.

Um objeto sem nada desenhado no quadro atual aparece como uma marca com um lápis na origem; um clique nela o seleciona.

| Ação | Como |
|---|---|
| Desenhar | Arraste com o botão esquerdo, a caneta ou um dedo. |
| Cancelar o traço | {key:MODAL_CANCEL} ou o botão direito enquanto desenha. Na borracha, eles param o arrasto (o que foi apagado fica; desfaça se quiser de volta). |
| Apagar | {key:GP_ERASE} (de novo volta a desenhar), Ctrl enquanto desenha, ou a ponta de borracha da caneta. Modo **Ponto** corta o traço no círculo; **Traço** apaga o traço inteiro. Apaga em todas as camadas destravadas e visíveis; com **Só a camada ativa** ligado (no cabeçalho, com a borracha, ou no botão direito), só nela. |
| Apagar em caixa | {key:GP_BOX_ERASE} e arraste um retângulo; {key:MODAL_CANCEL} ou o botão direito cancelam. No modo **Ponto** saem os pontos dentro da caixa e o traço se divide (não é criado ponto na borda; um traço fechado se abre); no modo **Traço** sai inteiro todo traço com um ponto dentro. Vale a mesma regra de camadas, com um passo de desfazer. |
| Retângulo, Círculo, Linha, Polilinha, Arco e Curva | Na barra à esquerda, o botão das formas (segure ou use o botão direito nele para escolher; também no botão direito da vista). Arraste: **Shift** faz quadrado ou círculo e prende linha, arco e polilinha em 45°; **Alt** desenha a partir do centro (Retângulo, Círculo, Linha e Arco). A Curva não usa Shift nem Alt. Ao soltar, a forma **espera**: arraste as alças (no Arco, a do meio; na Curva, as duas do meio); **G** move, **R** gira e **S** escala (clique, Enter ou a mesma tecla fixam; Esc desfaz só esse ajuste); setas para cima e para baixo mudam as subdivisões (também no cabeçalho); {key:GP_RADIUS} e {key:GP_STRENGTH} mudam o raio e a força. **Polilinha:** cada clique põe um ponto (arraste antes de soltar para ajustá-lo) e o último trecho segue o ponteiro. **E** (Linha, Arco, Curva e Polilinha) começa mais um trecho no fim: clique onde ele termina. **Enter** e o botão do meio confirmam o que se vê, inclusive o trecho que segue o ponteiro. Também confirmam, só com o que já foi posto: um clique fora das alças (que já começa outra forma; na Polilinha ele põe um ponto), trocar de ferramenta ou de quadro e navegar na vista, que continua navegando (roda, teclas da vista no Numpad, Home, Shift ou Ctrl + botão do meio, o gizmo de navegação). **Esc**, **Q** ou o botão direito cancelam. Um clique sem arrastar não faz nada (na Polilinha, é o primeiro ponto). O traço sai igual à prévia (Retângulo e Círculo fechados), com um passo de desfazer por forma. |
| Preencher (balde) | A ferramenta **Preencher** (balde, na barra à esquerda ou no botão direito) cria, com um clique dentro de uma área cercada por traços, **um traço fechado** com o material ativo, no plano de desenho, com um passo de desfazer. O material precisa ter **Preenchimento**: senão a vista oferece **Novo material de preenchimento**. São contorno os traços cujo material mostra o **Traço**, nas camadas escolhidas em **Camadas** (Visíveis, Ativa, Camada acima, Camada abaixo, Todas acima, Todas abaixo; camada oculta nunca conta). O cálculo usa o que aparece na vista: a área inteira precisa estar visível. **Precisão** aumenta a resolução; **Dilatar** (1 px) leva a cor por baixo das linhas (negativo deixa folga); **Espessura** é o raio da linha do traço criado ({key:GP_RADIUS} e os colchetes {key:GP_SMALLER} {key:GP_BIGGER} também mudam); **Simplificar** reduz os pontos. O status diz por que nada foi preenchido: clique em cima de uma linha, área aberta, área pequena demais, plano de lado ou camada travada ou oculta. Ilhas dentro da área são cobertas (sem buracos). O traço novo vai na camada ativa, por cima dos que já estão nela: para a cor ficar sob as linhas, preencha numa camada abaixo (no projeto 2D, a "Fills"). Com o Auto Key num quadro sem chave, a chave nova começa vazia, a não ser com **Desenho aditivo**. Esc ou o botão direito, antes de soltar o clique, cancelam. |
| Fechar vãos | Para um contorno com aberturas. Quando o balde acha a área aberta, o botão **Fechar vãos em 10 px e preencher** aparece embaixo da vista e repete o mesmo clique (20, 40, 80 e 100 px se precisar). Em **Opções do balde** (ou no botão direito), **Fechar vãos** tem o **Tamanho** em pixels da vista (0 desliga; não muda com o zoom), o modo **Estender** (prolonga cada ponta solta na sua direção) ou **Raio** (liga cada ponta solta à ponta mais próxima dentro do tamanho), **Colisão com traços** (a extensão para no primeiro traço que encontra) e **Auxílios visuais**: as linhas que fecham os vãos aparecem em azul enquanto o balde está escolhido; o primeiro clique abre o ajuste (roda ou PageUp / PageDown mudam o tamanho, **S** alterna Estender / Raio, **D** liga a colisão) e o clique seguinte preenche; Esc, o botão direito ou **Cancelar** saem sem preencher. As linhas de fechamento não ficam no desenho. |
| Raio / força | {key:GP_RADIUS} / {key:GP_STRENGTH}: mova o mouse e clique. {key:GP_SMALLER} e {key:GP_BIGGER} diminuem e aumentam o raio. |
| Cor e material | {key:GP_MATERIAL_MENU}, ou a amostra no cabeçalho. |
| Camada | {key:GP_LAYER_MENU}, ou a caixa no cabeçalho. |
| Menu de chaves | {key:GP_KEY_MENU}: inserir em branco, duplicar ou apagar a chave ativa. |
| Inserir chave em branco | {key:GP_BLANK_FRAME} |
| Menu do botão direito | Raio, força, ferramenta, cor, camada, chaves e **Sair do Modo Desenho** (nada que apague ou mova o objeto). |

- Os atalhos são os do Blender. Como no Blender, **B** é a borracha de caixa e a ferramenta Desenhar não tem tecla (use a barra à esquerda ou {key:GP_ERASE} de novo). **E** apagar é um extra do Tlender.
- **Cabeçalho do Modo Desenho**: cor e material, raio, força (na borracha, o modo), camada ativa, **Plano de desenho** e **Posição do traço**, **Auto Key** e o menu **Pincel**. A barra à esquerda tem Desenhar, Apagar, Preencher, o botão das formas e Interpolar. Com o balde, o cabeçalho mostra a cor, a Espessura, as Camadas e **Opções do balde**. Embaixo da vista aparecem a camada ativa e em que chave o próximo traço vai.
- **Cor**: a amostra mostra a cor como o traço aparece. Mudar a cor de um material repinta **todos** os traços feitos com ele (o menu diz quantos são). Para desenhar com outra cor sem mudar o que já está feito, use **Nova cor (material novo)**; há também o **material só de preenchimento**.
- **Avisos**: com o plano de desenho visto de lado, um aviso oferece **Olhar de frente para o plano** ou **Desenhar no plano da vista**. Se o traço ficar escondido atrás de uma malha, **Mostrar na frente** liga o **Na frente** do objeto (também em Propriedades > Dados): os traços passam a ficar por cima das malhas na vista. Com **Só a camada ativa**, a borracha avisa quando os traços ali estão em outra camada. Sem Auto Key, o status diz quando o traço ou a borracha mudou a chave de outro quadro.
- No toque (Tlender Mobile), o Modo Desenho tem a barra de toque própria: **Desenhar**, **Apagar**, **Preencher** (toque dentro da área: ela é preenchida ao levantar o dedo; dois dedos navegam sem preencher; **Raio -/+** muda a Espessura), **Retângulo**, **Círculo**, **Linha**, **Polilinha**, **Arco** e **Curva** (um dedo ou a caneta arrasta a forma e as alças, que são maiores no toque; na Polilinha cada toque põe um ponto, e dá para arrastar antes de levantar para ajustá-lo; enquanto a forma espera, **Confirmar**, **Cancelar** e **Subdiv -/+** aparecem no começo da barra, com **Estender** na Linha, no Arco e na Curva: toque nele e depois onde o novo trecho termina; Shift e Alt da barra valem no arrasto; dois dedos confirmam o que já foi posto e navegam), **Caixa** (toque e arraste o retângulo com um dedo ou a caneta; toque de novo em **Caixa** para desistir; com dois ou três dedos a vista é navegada e a caixa continua armada), a cor, **Raio -/+**, **Força -/+**, **Camada**, **< Quadro** e **Quadro >**, **Em branco**, **Duplicar**, **Chaves** e **Sair do modo**; depois Esc, Ctrl (apaga enquanto segurado), Desfazer, Refazer e as vistas. As teclas que não fazem nada no modo não aparecem.
- A pressão da caneta muda o raio e a força (menu Pincel). Com dois ou três dedos a vista é navegada e o traço começado é descartado. Um passo de desfazer por traço.
- **Traço** (menu Pincel, como no Blender): o desenho usa todas as amostras da caneta, do dedo e do mouse, não só uma por quadro da tela. **Estabilizar o traço** (desligado; Raio 40 px, Fator 0,9) faz o traço seguir o ponteiro com atraso; **Suavização ativa** (0,35) alisa a ponta enquanto você desenha; **Pós-processamento** (ligado), ao soltar, aplica **Suavizar** (0) em **Iterações** e **Simplificar** (0,4 px) tira os pontos que não mudam a forma nem a pressão. Não há atalho para o estabilizador.
- **Plano de desenho**: Vista, Frente X-Z (o padrão), Lado, Topo ou Cursor, passando pela origem do objeto ou pelo Cursor 3D.
- **Quadros**: sem chave até o quadro atual, o primeiro traço cria uma. Com o Auto Key ligado, desenhar em outro quadro cria uma chave nova (em branco, ou uma cópia com **Desenho aditivo**); sem ele, o traço vai na chave mostrada. Cada chave vale até a próxima. Com a animação parada, o onion skin mostra a chave anterior (verde) e a seguinte (roxa).
- **Render**: os traços são compostos por cima da imagem de todos os motores (F12, Ctrl+F12 e --render), sem onion skin; com filme transparente o alfa acompanha. Câmeras panorâmicas não mostram os traços.
- **Linha do tempo e Dope Sheet**: as chaves do Grease Pencil aparecem com as outras (no Dope Sheet há uma linha por objeto e uma por camada, a de cima primeiro; o cadeado trava e o olho oculta a camada). Clique seleciona (Shift soma), arraste ou {key:AE_GRAB} move, {key:AE_DELETE} exclui; o botão direito tem o **Tipo de keyframe**, **Inserir chave em branco** e **Duplicar a chave ativa**. No Modo Desenho, {key:GP_KEY_MENU} e {key:GP_BLANK_FRAME} sobre a linha do tempo valem para o desenho. Uma chave solta sobre outra a substitui; as chaves de uma camada travada não mudam. Seta para cima e para baixo pulam também por elas. O Editor de action, o Editor de gráficos e os conjuntos de canais não as mostram; escalar chaves ainda não vale para elas.
- **Duplicar, copiar e colar chaves** (linha do tempo e Dope Sheet): {key:AE_DUPLICATE} duplica as chaves selecionadas e as cópias seguem o mouse (clique ou Enter confirma; Esc ou o botão direito cancelam). {key:AE_COPY} copia e {key:AE_PASTE} cola com a primeira chave copiada no quadro atual, mantendo o espaçamento; a chave que já estiver num quadro de destino é substituída. **Copiar** e **Colar** também estão no menu do botão direito. Chaves copiadas de **uma** camada vão à **camada ativa** do objeto ativo; de **duas ou mais**, cada uma vai à camada de mesmo nome no objeto de origem (ou no ativo, se a origem não estiver mostrada), e o que não tem destino fica de fora, com aviso. Camadas travadas podem ser copiadas, mas não recebem cópias. As chaves coladas ficam desmarcadas. Copiar só chaves de curvas (sem nenhuma do Grease Pencil) esquece as do Grease Pencil copiadas antes. A cópia divide o desenho com a original até uma das duas ser editada, e é esquecida ao criar ou abrir outro arquivo.
- **Modo Edição (selecionar traços inteiros)**: {key:TOGGLE_EDIT} entra e sai (do Modo Desenho, volta ao Modo Desenho); há também o botão **Modo Edição** embaixo da vista, o botão direito e o seletor de modo. {key:MODE_POSE_TOGGLE} vai ao Modo Desenho. **Clique** num traço o seleciona sozinho; **Shift** + clique soma ou tira; clique no vazio desmarca tudo. **Arraste** faz uma caixa (também {key:SELECT_BOX}): um traço com qualquer ponto dentro é selecionado inteiro; **Shift** soma e **Ctrl** tira. {key:SELECT_ALL} seleciona tudo, {key:DESELECT_ALL} desmarca e {key:SELECT_INVERT} inverte. Valem os traços do quadro atual nas camadas visíveis e destravadas. Os selecionados ganham uma linha laranja (num preenchimento sem traço, o contorno), e embaixo da vista aparece quantos são. Cada mudança de seleção é um passo de desfazer. No toque: toque num traço, arraste um dedo para a caixa, navegue com dois dedos; na barra, **Shift** soma, **A** seleciona tudo, há **Desmarcar tudo**, **Inverter** e **Desenhar**, e **Tab** sai. **Mover, girar e escalar**: {key:GRAB}, {key:ROTATE} e {key:SCALE} transformam os traços selecionados em torno do ponto mediano deles (o Mover livre anda no plano da vista: na vista de frente, o plano de desenho Frente). Como nos objetos: X, Y e Z prendem num eixo (de novo: no outro conjunto de eixos; mais uma vez: solta), Shift + eixo prende no plano, dá para digitar o valor, Ctrl anda em passos e o ímã encaixa o Mover, levando o ponto mediano ao alvo. Clique ou Enter confirma (um passo de desfazer); Esc ou o botão direito devolve tudo exatamente como estava. A espessura dos traços não muda, e outra chave que dividia o mesmo desenho continua como era. Os três também estão no menu do botão direito. No toque: selecione, toque em **G**, **R** ou **S** na barra, arraste um dedo (ele move como num touchpad) e levante para confirmar; **Esc** na barra cancela. Duplicar e excluir traços ainda não está disponível; a seleção de pontos e segmentos também não.
- **Excluir, duplicar e material (Modo Edição)**: {key:GPE_DELETE_MENU} abre o menu **Excluir** com **Excluir traços** (os selecionados) e **Excluir quadro ativo** (a chave de desenho que a camada ativa mostra, com todos os traços dela). {key:GPE_DUPLICATE} **duplica** os traços selecionados e as cópias seguem o mouse, como em {key:GRAB}: clique ou Enter confirma; Esc ou o botão direito deixam as cópias no lugar dos originais. As cópias ficam selecionadas e em cima dos originais. Para **trocar o material** dos traços selecionados: em **Propriedades > Material**, escolha o slot e clique em **Atribuir** (**Selecionar** e **Desmarcar** marcam ou desmarcam os traços daquele material); ou o botão direito > **Atribuir material**. Duplicar, Excluir e Atribuir material também estão no botão direito. Cada ação é um passo de desfazer, e camadas travadas ou ocultas ficam fora. No celular, a barra de toque tem **Duplicar** (arraste um dedo para mover as cópias e levante para confirmar), **Material** (escolha o material e toque em Atribuir) e **X** (o menu Excluir).
- **Interpolar (quadro intermediário)**: num quadro **entre duas chaves** da camada, {key:GP_INTERPOLATE} no Modo Desenho mostra na hora o desenho intermediário numa chave **Breakdown**. Mova o mouse para os lados (meia largura da vista = 100%) ou use a roda (1% por passo) para mudar o **Shift**; o texto embaixo da vista mostra o Shift e a posição entre as duas chaves. Clique, **Enter** ou **Confirmar** aplicam (um passo de desfazer, "Interpolar"); **Esc**, o botão direito ou **Cancelar** devolvem tudo como estava. A ferramenta **Interpolar** (barra à esquerda ou botão direito) faz o mesmo arrastando, e soltar confirma; pelo menu, o intermediário espera e só um arrasto muda o Shift. No **Modo Edição**, {key:GPE_INTERPOLATE} usa só os traços **selecionados nas duas chaves** (vá a cada chave e selecione). Os traços formam pares **pela ordem** (o 1º com o 1º); o traço com menos pontos é redistribuído; posição, raio, opacidade, suavidade e opacidade do preenchimento são interpolados; material e fechado vêm da chave anterior. Traços a mais da chave **anterior** são copiados sem mudar e os a mais da **seguinte** ficam fora (o status avisa quantos). Rodar de novo num quadro Breakdown o refaz; uma chave comum no quadro não é trocada. **Opções de interpolar** (cabeçalho com a ferramenta, ou botão direito): **Camada ativa** ou **Todas as camadas** (as travadas e ocultas ficam fora), **Inverter** (automático evita traços cruzados), **Excluir Breakdowns**, **Suavizar** e **Iterações**. Se não há uma chave antes e outra depois, ou só outra camada as tem, o status diz o que fazer. No celular, toque em **Interpolar** na barra, arraste um dedo para os lados e toque em **Confirmar** ou **Cancelar**.
- **Interpolar sequência (vários quadros de uma vez)**: {key:GP_INTERP_SEQ} no Modo Desenho, ou {key:GPE_INTERP_SEQ} no Modo Edição (só os traços selecionados nas duas chaves), cria de uma vez chaves **Breakdown** entre as duas chaves vizinhas, em ritmo **linear**, sem ajuste de Shift. A chave **anterior** é a mostrada no quadro atual (também vale estando em cima dela; os quadros antes dela não mudam) e a **seguinte** é a primeira depois. **Passo da sequência** (nas **Opções de interpolar**) põe uma chave a cada tantos quadros, contados da anterior (1 = todos). As outras opções (camadas, inverter, excluir Breakdowns, suavizar) valem como na interpolação de um quadro, e cada chave sai como ela faria ali. Com **Excluir Breakdowns**, as Breakdowns ignoradas que caírem num quadro do passo são substituídas e as outras ficam. Tudo é um passo de desfazer, "Interpolar sequência". Se as duas chaves estão em quadros vizinhos (como logo depois de uma sequência) ou o Passo é maior que o intervalo, nada muda e o status avisa. Também está no botão direito, na barra à esquerda do Modo Edição, no cabeçalho com a ferramenta **Interpolar** e, no celular, no botão **Sequência** da barra de toque (se um intermediário estiver esperando, ele é descartado antes).
- **Propriedades > Dados**: **Na frente**; a lista de **Camadas** (adicionar, remover, subir e descer; ícones de onion skin, cadeado e olho), o nome, a opacidade e, em **Ajustes da camada**, a **Cor do matiz** e o **Fator do matiz** (uma cor misturada sobre os traços; não é a cor do lápis, e com fator 0 não muda nada); e o **Onion skin** (modo Quadros, Quadros-chave ou Selecionados, quantos antes e depois, opacidade, esmaecer, cores e filtro por tipo de chave). O menu de sobreposições da vista liga e desliga o onion skin na vista.
- **Propriedades > Material**: **Traço** e **Preenchimento**, cada um com mostrar e cor (com alfa), o aviso de quantos traços o material pinta e **Novo material para os próximos traços**.
- Ainda não há: no Modo Edição, copiar e colar traços e a edição de pontos; escultura de traços, modificadores e importação ou exportação (os exportadores pulam o objeto).
@see add-objects viewport-overlays

## Hair e espalhar objetos {#hair}
@tags hair cabelo pelo pelagem fios guias filhos curves interpolar agrupar clump frizz cachear curl ruido noise tranca braid aparar trim espalhar scatter instancias pedras arvores densidade poisson dinamica fisica
Um objeto hair cresce numa malha (a superfície): {key:ADD_MENU} > Hair com a malha ativa: Hair vazio, Pelagem, Cabelo longo e Espalhar objetos (os objetos selecionados junto com a superfície são os espalhados). O hair fica filho da superfície e segue a deformação dela (armature, shape keys).
- **Guias**: poucas curvas editáveis presas a triângulos da superfície (penteadas no Modo Sculpt). **Fios gerados**: milhões de filhos espalhados na superfície, cada um interpolando as 4 guias mais próximas (como o Interpolate Hair Curves do Blender), feitos na GPU a cada mudança e desenhados como linhas; o render usa os mesmos fios, como fitas viradas para a câmera.
| Painel (Propriedades > Dados) | Ajustes |
|---|---|
| Superfície | A malha, Fixar guias de novo (depois de editar a malha) e Gerar: Fios ou Objetos (espalhar). |
| Distribuição | Quantidade ou Densidade (por m²), distância mínima (Poisson disk), semente, máscara por grupo de vértices ou pelo vermelho de uma imagem nas UVs, inverter. |
| Fios | Gerar filhos (desligado: as guias são o hair), raio na raiz e na ponta, segmentos na viewport e no render, Exibir na viewport (a fração desenhada), nível de detalhe, mostrar guias e cor. |
| Guias | Crescer guias ao longo das normais e Apagar guias. |
| Modificadores de hair | A pilha, na ordem: Comprimento, Agrupar (clump), Frisar (frizz), Cachear (curl), Ruído, Trança e Aparar, cada um ligado na viewport e no render. |
| Objetos espalhados | Os objetos (um sorteado por ponto), escala e escala aleatória, inclinação aleatória, alinhar à normal e giro aleatório. |
| Dinâmica | Solver Fios realistas (GPU), o padrão, Fios (inércia) ou Mola; rigidez, flexão, inércia, atrito entre fios, volume, colisão com a superfície e com a cena, cache e bake (tópico Dinâmica do hair). |
- Desempenho: a tabela dos filhos (raízes, guias e pesos, 64 bytes por fio) é feita uma vez por mudança; a cada quadro só a GPU refaz os pontos (1 milhão de fios de 9 pontos em poucos milissegundos), lendo a superfície já deformada pelo skinning na GPU. Parado, nada é refeito. Use Exibir na viewport e o nível de detalhe em cenas com dezenas de milhões.
- Material do hair (painel Fios): Próprio (o material do slot do hair; sem material: a cor do hair), Da superfície (cada fio usa o material da face onde nasce) ou Cor da superfície (o material do hair com a cor da superfície na raiz). Tópico Materiais de hair.
- .tlend guarda o hair (guias, ajustes, modificadores, objetos espalhados e dinâmica); a dinâmica usa a física das partículas (campos e colisão) e tem uma interface de solvers para a física avançada que virá.
> As fitas do render são triângulos (2 por segmento): 1 milhão de fios de 6 segmentos ocupam cerca de 1,3 GB.
@see hair-sculpt hair-dynamics hair-shading curves skinning force-fields collision

## Pentear o hair (Modo Sculpt) {#hair-sculpt}
@tags sculpt grooming pentear comb apagar adicionar densidade gancho snake hook crescer encolher pincar pinch inflar puff suavizar smooth deslizar slide simetria pincel
{key:TOGGLE_EDIT} (ou o seletor de modo) num objeto hair entra no Modo Sculpt dele: as guias aparecem por cima dos fios e os pincéis do cabeçalho agem onde o hair é visto, na superfície posada.
| Pincel | O que faz |
|---|---|
| Pentear | Arrasta os pontos com o mouse, mantendo o comprimento. |
| Apagar | Tira as guias sob o pincel. |
| Adicionar | Guias novas na superfície sob o mouse, com o comprimento e a forma das vizinhas (Interpolar) ou retas. |
| Densidade | Adiciona guias sem passar da distância mínima; com Ctrl tira as próximas demais. |
| Gancho | Puxa a ponta e o resto vem atrás (Snake Hook). |
| Crescer/Encolher | Alonga (Ctrl: encurta) as guias. |
| Pinçar | Junta as guias no centro do pincel (Ctrl: separa). |
| Estufar | Levanta as guias na direção da normal (Ctrl: deita). |
| Suavizar | Tira dobras. |
| Deslizar | Move as raízes pela superfície. |
- {key:BRUSH_RADIUS} / {key:BRUSH_STRENGTH}: raio e força com o mouse; o botão de Simetria X repete o pincel do outro lado (o círculo espelhado aparece fraco).
- Cada traço é um passo de desfazer; enquanto um traço adiciona ou apaga guias, os fios gerados esperam o fim dele.
- Menus do cabeçalho: Selecionar (Tudo, Nada, Inverter, Aleatório) escolhe as guias em que os pincéis mexem; Curvas tem Encaixar na superfície mais próxima (prende as raízes de novo depois de mudar a malha), a lista de pincéis e Apagar guias.
@see hair weight-paint

## Dinâmica do hair {#hair-dynamics}
@tags dinamica fisica hair cabelo simulacao gpu tempo real bake cache colisao volume atrito vento inercia rigidez fios realistas tressfx
Ligue o painel Dinâmica (Propriedades > Dados do hair) e dê play: as guias são simuladas a cada quadro e os fios gerados seguem as guias simuladas.
| Solver | Como é |
|---|---|
| Fios realistas (GPU) | O padrão. Na GPU (com a referência na CPU, o mesmo código): fios de pontos com a forma de repouso (forte na raiz), flexão e torção mantidas no referencial que vem da raiz (cachos não se desfazem), comprimento fixo, atrito entre fios e preservação de volume numa grade (os fios não se amontoam), colisão com a própria superfície por um campo de distância da malha deformada a cada quadro e com os objetos com Colisão, campos de força da cena e resistência do ar. Estável com passos grandes. |
| Fios (inércia) | O de antes, na CPU: inércia, flexão, colisão com a superfície e com a cena. |
| Mola (simples) | Arquivos antigos: sem inércia. |
- Ajustes: Rigidez (volta à forma de repouso), Rigidez na ponta (a da ponta em relação à raiz), Flexão, Inércia (1: o cabelo atrasa e balança quando a cabeça vira; 0: acompanha rígido), Amortecimento, Gravidade, Iterações, Subpassos, Esticamento máx., Atrito entre fios, Volume, Resistência do ar, Colidir com a superfície (distância e atrito) e Simular na GPU.
- Tempo real: cada quadro tocado é guardado no cache (barra da linha do tempo); voltar a um quadro guardado não simula de novo, e pular para a frente simula os quadros do meio. Quando o próximo quadro não está no cache, o play mostra todos os quadros (como o Blender), sem pular.
- **Bake**: simula o intervalo da cena do primeiro quadro e guarda todos (na memória, ou em disco com Bake em disco: um arquivo por quadro em `<arquivo>_hair/<objeto>/`); depois o hair toca o bake e os ajustes ficam travados até Liberar bake. O bake também está em Física > Simulações da cena (Bake de tudo).
- O painel mostra onde o último quadro rodou (GPU ou CPU) e quanto levou.
@see hair hair-sculpt force-fields collision

## Materiais de hair e predefinições {#hair-shading}
@tags hair cabelo pelo material shader principled hair chiang huang melanina toon anime estilizado hair info particle info agua gota chuva faisca predefinicao preset cor da superficie
Os fios renderizados são fitas com a coordenada ao longo do fio e através dele; os nodes de hair do Shader Editor ({key:ADD_MENU} > Shader / Entrada) usam isso como o Cycles usa as curvas.
| Node | O que faz |
|---|---|
| BSDF Hair Principled | O do Cycles: modelo Chiang (fibra redonda, R/TT/TRT com rugosidade longitudinal e azimutal, revestimento, IOR, deslocamento das cutículas) ou Huang (fibra elíptica com a proporção, pesos de cada lobo, campo próximo ou distante). Parametrização: Coloração direta, Concentração de melanina (com a vermelhidão e a tinta) ou Coeficiente de absorção; Cor aleatória e Rugosidade aleatória por fio. Bate com o Cycles 5.1 a ~2% (Chiang) e ~1% (Huang). |
| BSDF Hair | O Hair BSDF antigo do Cycles (Kajiya-Kay): Reflexão ou Transmissão, com rugosidade U/V e deslocamento. |
| BSDF Hair Toon | Estilizado (só do Tlender): cor da raiz à ponta, faixas com suavidade, um brilho em anel deslocado (o "angel ring" dos animes) e um segundo, e borda. |
| Informações do hair | É fio, Interceptação (0 na raiz, 1 na ponta), Comprimento, Espessura, Normal tangente, Aleatório, UV da raiz e Cor da superfície (a cor do material da superfície na raiz). |
| Informações da partícula | Índice, Aleatório, Idade, Tempo de vida, Localização, Tamanho, Velocidade e Velocidade angular das partículas Esfera (no render e na viewport renderizada). |
- **Material do hair**: Próprio, Da superfície ou Cor da superfície (painel Fios do hair). Na viewport cada fio aparece com a cor do seu material (Sombreamento > Cor Material).
- **Predefinições** (Propriedades > Material > Predefinição... ou o menu ao lado dos slots, e o botão Predefinição... do Shader Editor): Água realista, Água estilizada, Gota de chuva, Faísca e os cabelos (castanho, loiro, ruivo, pelo de animal, anime, pintado). As predefinições de partículas Chuva e Faíscas já usam a gota e a faísca.
- .blend: Principled Hair, Hair BSDF, Hair Info e Particle Info entram e saem (4.0 a 5.3); o BSDF Hair Toon é só do Tlender.
@see hair hair-sculpt particles shader-editor

## Pelagem animada e hair do Blender {#hair-fur}
@tags pelagem pelo fur personagem animado armature skinning tempo real renderizado viewport desempenho milhoes fios importar blender curves particulas hair emissor legado
Um personagem com pelagem (hair numa malha deformada por uma armature) toca em todas as vistas sem passar os fios pela CPU:
- **Sólido / Prévia do material**: os fios são feitos na GPU a partir das posições do skinning da GPU da superfície; parado, só o desenho.
- **Tempo real**: o hair é um objeto dinâmico do motor, com nível de aceleração próprio. A cada quadro em que o corpo, as guias ou a câmera mudam, a GPU faz os fios e as fitas viradas para a câmera e o nível é refitado: nada é convertido de novo (antes, cada quadro convertia a cena inteira). Até 2 M de triângulos por hair: com mais fios, os primeiros (uma amostra uniforme), mais largos. Com LOD ligado no hair, longe da câmera (mais de 3 m) fica só uma parte dos fios, mais larga. As fitas recebem e fazem sombra pelos raios.
- **Renderizado (Ray Tracing, Render X)**: a viewport usa até 4 M de triângulos de fitas por hair (1 M durante o play, quando cada quadro monta a cena de novo); o F12 usa todos os fios.
- **Dinâmica** (o solver de fios realistas na GPU) funciona no play junto com a armature.
### Importar do Blender
Arquivo > Importar > Blender (.blend):
- **Objetos Curves** (o hair novo do Blender 3.3+): as curvas guias, presas na superfície (o objeto Surface do Curves), com o raio da raiz e da ponta. Os grupos de nodes de hair do Blender viram os ajustes do hair: Interpolate Hair Curves (filhos, densidade, quantidade na viewport, semente), Generate Hair Curves (guias crescidas, aproximado), Clump, Frizz, Curl, Noise, Trim e Braid Hair Curves (modificadores de hair) e Set Hair Curve Profile (raio). Surface Deform e Attach Hair Curves to Surface não precisam: o hair segue a superfície sozinho. Outros grupos aparecem no relatório.
- **Sistemas de partículas** (os legados): Hair vira um objeto hair na malha emissora com cada fio pai como guia (no mesmo lugar do Blender), os filhos (Interpolado; Simples fica aproximado), clump, kink (Curl, Braid; os outros aproximados), roughness, raio, passos de exibição e de render e o material do slot. Emissor vira um sistema de partículas com os ajustes (quantidade, início, fim, vida, velocidades, física, tamanho, massa, arrasto, renderizar como objeto).
- Anexar uma cena (importar ou colar) leva os sistemas de partículas junto.
@see hair hair-dynamics realtime import-export particles

## Modelagem hard surface {#hard-surface}
@tags hard surface bevel chanfro inset loop cut faca knife bisect bridge fill grid fill dissolver rip split separar extrudar spin poke triangular subdividir crease peso de bevel looptools edge flow snapping encaixe ajustar ultima operacao f9
A aba Hard Surface (no alto, ao lado de AnimGraph) abre uma vista 3D grande no Modo Edição. A barra comum tem as ferramentas do Blender com manipuladores (Extrudar, Inset, Bevel, Loop Cut, Faca, Spin, Deslizar, Encolher...; tópico Ferramentas do Modo Edição, em todas as abas) e ao lado dela fica a coluna de extras, também em todas as abas no Modo Edição: Bridge, Preenchimento em grade, Poke, Subdividir, Dissolver limitado, Crease, Peso de bevel, LoopTools e Fluxo das arestas. As mesmas ferramentas estão em Malha > Hard surface, no menu Aresta ({key:EDGE_MENU}) e no menu de contexto.
- No Modo Edição a barra também tem Mesclar ({key:MERGE_MENU}), Mesclar por distância interativo, Solda no alvo e Auto Merge. No Modo Objeto ela mostra os booleanos não destrutivos (diferença {key:BOOL_DIFFERENCE}, união, interseção), o corte desenhado ({key:BOXCUT}), os modificadores mais usados (Mirror, Bevel, Solidify, Array, Subdivision Surface, Weighted Normal), Unir ({key:JOIN}), Mesclar malhas e Adicionar curva Bézier.
- **Ajustar última operação** ({key:MESH_REDO_PANEL}): o painel no canto inferior esquerdo da vista mostra os ajustes da última operação (segmentos, largura, perfil, cortes...); mudar um valor refaz a operação na hora. Ele vale até a próxima mudança na cena.
- As operações trabalham só na região da seleção: numa malha de milhões de triângulos o custo é o da região (mais uma reconstrução da malha), e o painel guarda só essa região.
| Ferramenta | Atalho | Durante |
|---|---|---|
| Bevel das arestas / dos vértices | {key:MESH_BEVEL} / {key:MESH_BEVEL_VERTS} | Mouse: largura. Roda: segmentos. P: perfil. M: tipo de largura. C: limitar sobreposição. H: endurecer normais. V: vértices. Shift: devagar, Ctrl: passos. |
| Inset | {key:MESH_INSET} | Mouse: espessura (Ctrl: profundidade). I: individual. B: borda. O: para fora. E: espessura uniforme. |
| Loop Cut e deslizar | {key:MESH_LOOPCUT} | Passe o mouse: o corte aparece em amarelo. Roda: número de cortes. Clique corta e o mouse desliza o loop (E uniforme, F inverter); botão direito deixa no meio. |
| Faca | {key:MESH_KNIFE} | Cliques adicionam pontos, com encaixe em vértices (verde) e arestas (vermelho; Ctrl: o meio, ciano). Z: cortar através. C: ângulos de 45°. Clicar no primeiro ponto fecha o corte (um laço dentro de uma face vira uma face). Enter corta. |
| Deslizar arestas / vértice | {key:GRAB} duas vezes | Arestas: deslizam sobre as faces vizinhas. Um vértice: desliza na aresta mais perto do mouse. |
| Encolher / inflar | {key:MESH_SHRINK_FATTEN} | Ao longo das normais, com espessura uniforme (Alt: sem). |
| Crease / Peso de bevel | {key:MESH_CREASE} | O valor por aresta (0 a 1) que a Subdivisão e o modificador Bevel usam. |
| Preencher | {key:MESH_FILL} | Uma face no loop selecionado (ou uma aresta entre dois vértices). |
| Conectar caminho de vértices | {key:MESH_CONNECT} | Corta as faces entre os vértices selecionados. |
| Rasgar (Rip) | {key:MESH_RIP} | Separa as faces do lado do mouse e já move. |
| Separar faces / em objeto | {key:MESH_SPLIT} / {key:MESH_SEPARATE} | Split: as faces ganham vértices próprios. Separar: seleção, por material ou por partes soltas. |
| Menus Vértice, Face, Extrudar | {key:MESH_VERTEX_MENU}, {key:MESH_FACE_MENU}, {key:MESH_EXTRUDE_MENU} | Extrudar ao longo das normais e faces individuais, Poke, Triangular, Grade... |
- Também: Bridge de loops de arestas (dois loops, ou duas faces opostas: elas viram um túnel), Preenchimento em grade, Dissolver vértices/arestas/faces/limitado ({key:MESH_DISSOLVE} pelo modo de seleção), Triangular ({key:MESH_TRIANGULATE}), Triângulos em quads ({key:MESH_TRIS_TO_QUADS}), Subdividir, Spin (no cursor 3D, eixo da vista), Poke, Duplicar ({key:EDIT_DUPLICATE}), Bisseção. Malha > Normais ({key:MESH_NORMALS_MENU}): Inverter (as faces selecionadas viram do outro lado), Recalcular para fora ({key:MESH_NORMALS}) e para dentro ({key:MESH_NORMALS_INSIDE}): cada parte ligada da seleção fica com as faces no mesmo sentido, para fora ou para dentro do volume.
- LoopTools e Set Edge Flow (os add-ons preferidos de quem faz hard surface): Círculo, Relaxar, Espaçar, Achatar e Fluxo das arestas; Conectar anel (o Swift Loop do 3ds Max / Maya) corta um loop pelas arestas selecionadas de um anel.
- Seleção: {key:MESH_SELECT_SIMILAR} (semelhantes por normal, área, material, comprimento, crease...), {key:MESH_SELECT_MORE} / {key:MESH_SELECT_LESS}, {key:SELECT_LINKED} e {key:SELECT_LINKED_PICK} (param nas seams), arestas vivas, faces planas ligadas, desmarcar alternados.
- **Snapping** ({key:SNAP_TOGGLE}, o ímã no alto da vista): ao mover (G), a seleção encaixa no vértice, aresta, meio da aresta, face ou perpendicular sob o mouse (Incremento: os passos de Ctrl); o ponto que encaixa pode ser o mais próximo, o centro, a mediana ou o ativo; Alinhar a rotação ao alvo gira objetos pela normal da face. Ctrl durante a transformação inverte o snapping. Os ajustes ficam no arquivo.
> Atalhos iguais aos do Blender; o Alt+S do Modo Edição é Encolher/inflar (limpar escala continua nos Modos Objeto e Pose).
@keymap MESH
@see weighted-normal edit-mode smooth-shading

## Modificadores {#modifiers}
@tags modificadores pilha modifier stack mirror espelho bevel chanfro solidify array subdivision subdivisao weld triangulate screw displace aplicar nao destrutivo
Cada objeto tem uma pilha de modificadores, como no Blender: a malha guardada não muda, e cada modificador age sobre o resultado do anterior, de cima para baixo. A pilha fica em Propriedades > Modificadores.
| Modificador | O que faz |
|---|---|
| Mirror | Espelha em X/Y/Z (pelo objeto ou por outro objeto), com corte (bisect), solda na emenda, recorte e grupos .L/.R trocados. |
| Bevel | Chanfra arestas (todas, por ângulo ou pelo peso do chanfro), com segmentos, perfil, limite de sobreposição e Harden Normals. |
| Boolean | Diferença, união ou interseção com outro objeto; solvers Exato e Rápido. Smart Bevel (como o do Maya e do 3ds Max 2027): Largura do chanfro > 0 chanfra logo depois do corte as arestas onde o corte encontra o objeto, com Segmentos, Perfil e Endurecer normais; antes, as arestas muito curtas da costura (menos de meia largura) se juntam, para o chanfro não fazer faces sem área. |
| Solidify | Dá espessura, com aro, só o aro, deslocamento e normais de qualidade. |
| Array | Cópias por deslocamento relativo, constante ou de um objeto; contagem ou comprimento; solda e tampas. |
| Subdivision Surface | Catmull-Clark como o OpenSubdiv do Blender (níveis da viewport e do render, vincos, superfície-limite) ou Simples. |
| Weld | Solda vértices próximos (todos ou só os ligados). |
| Triangulate | Quads e n-gons em triângulos (métodos do Blender, mínimo de vértices). |
| Screw | Gira o perfil em volta de um eixo, com passo, iterações e solda. |
| Displace | Desloca pela normal ou por X/Y/Z, com força, nível médio e grupo de vértices. |
| Mask | Mostra só os vértices de um grupo (ou dos grupos dos ossos selecionados de uma armature), com limiar e inverter. |
| Surface Deform | A malha segue a superfície de outro objeto (roupa sobre o corpo): Vincular guarda o lugar de cada vértice nas faces mais próximas do alvo em repouso; Decaimento, Força e grupo de vértices. |
| Mesh Deform | Uma gaiola fechada deforma a malha de dentro: Vincular guarda os pesos de cada vértice nos vértices da gaiola (coordenadas de valor médio). |
| Decimate | Reduz as faces mantendo a forma. Colapso: Proporção (0,5 deixa metade dos triângulos; Triangular deixa tudo em triângulos); Desfazer subdivisão: cada duas Iterações desfazem um nível; Planar: junta faces e arestas abaixo do Limite de ângulo. O painel mostra a contagem de faces. |
| Remesh | Refaz a malha em quads sobre o volume. Voxel (Tamanho do voxel), Blocos e Suave (Profundidade da octree e Escala; Remover partes soltas com Limiar); Sombreamento suave. UVs e grupos não passam: é uma superfície nova. |
| Shrinkwrap | Encosta os vértices no Alvo: Ponto mais próximo da superfície, Projetar (pela normal ou pelos eixos marcados, Positivo/Negativo, Limite, Descartar faces) ou Vértice mais próximo. Deslocamento com o Modo de encaixe (Na superfície, Dentro, Fora, Fora da superfície, Acima da superfície) e grupo de vértices. |
| Lattice | Deforma a malha pela gaiola de um objeto Lattice ({key:ADD_MENU} > Lattice, ou "Criar lattice em volta do objeto" no painel). Os pontos da gaiola se movem no Modo Edição do objeto Lattice; Resolução U/V/W e Interpolação (Linear, Cardinal, B-Spline) ficam no painel, com Força e grupo de vértices. |
| Nonlinear | Seis deformações ao longo de um eixo, num modificador só (Modo): Curvar (Curvatura é o ângulo entre os dois limites; o eixo vira um arco com o mesmo comprimento), Torcer (Ângulo inicial e final), Afunilar (Abertura inicial e final da seção, mais Curva para uma barriga ou cintura), Esmagar e esticar (Fator positivo estica e afina, negativo esmaga e engorda mantendo o volume do meio; Expansão e Posição da expansão máxima), Senoide e Onda (Amplitude, Comprimento de onda, Fase, Atenuação; a Onda é circular e usa Raio mínimo e máximo). Limite inferior e superior dizem onde age ao longo do eixo; fora deles a malha segue rígida. Alça: um objeto (um Empty, por exemplo) cujos eixos e origem valem para o deformador; mover, girar ou escalar a alça muda a deformação. Envelope e grupo de vértices dosam o efeito. Com os ajustes padrão nada se move. |
| Cluster | Os vértices de um grupo seguem uma alça (outro objeto) pelo peso de cada um: mova, gire ou escale a alça e eles vão junto. "Criar alça" põe um Empty no meio dos vértices do grupo, já vinculado; escolher um objeto no campo Alça vincula como está. "Vincular de novo como está" faz da posição atual da alça o repouso (a malha volta à forma de entrada). Envelope dosa o efeito. |
| Soft Mod | A alça puxa a malha em volta do Centro da atenuação, com a força caindo até o Raio da atenuação pela Curva da atenuação (Suave, Linear, Esfera, Raiz, Agudo, Constante), sem precisar de grupo de vértices: bom para ajustes de silhueta. O centro nasce na origem da alça. Envelope e grupo de vértices dosam o efeito. |
| Delta Mush | Suaviza o que os modificadores de cima fizeram (um Armature com pesos duros, por exemplo) e devolve por cima o detalhe da malha em repouso: dobras e torções saem limpas sem a malha perder a forma. Iterações de suavização e Passo da suavização dizem quanto suaviza; Detalhe devolvido 1 traz todo o detalhe (0 deixa a malha só suavizada); Fixar os vértices de borda segura as bordas abertas. Ponha depois do Armature; precisa dos mesmos vértices da malha do objeto (nada que crie vértices antes dele). Malha sem deformação, ou só movida rígida, sai como entrou. |
| Wire | Uma curva puxa a malha perto dela (sobrancelhas, lábios, pregas de roupa). Curva: o objeto de curva que você edita ou anima; Curva base: outra curva com as mesmas splines e pontos, que guarda a forma em repouso ("Criar curva base" copia a curva e esconde a cópia). Cada vértice a menos da Distância de atenuação da curva base acompanha o ponto mais próximo da curva: anda com ele, gira com a direção da curva (Rotação) e pode afastar ou aproximar (Escala); a força cai pela Curva da atenuação. Envelope e grupo de vértices dosam o efeito. |
| Proximity Wrap | A malha segue a superfície de outra malha (a Malha condutora) pela proximidade, sem pintar pesos e sem dados de vínculo: roupa e acessórios sobre o corpo. Escolher a condutora vincula como está; "Vincular de novo como está" refaz o repouso. Modo: Manter a distância (cada vértice guarda a distância e o lado da superfície), Encostar (vai para a superfície) e Rígido por peça (cada parte ligada da malha anda inteira, sem deformar: botões, placas). Distância de atenuação limita o alcance (0: a malha inteira segue); Iterações de suavização alisam o movimento. A condutora precisa manter os vértices da própria malha (Armature, shape keys e deformadores servem; Subdivision nela, não). |
| Tension | Grava, como atributos de vértice, quanto a malha encolhe ou estica em relação ao repouso (a ideia do dgaTension do Maya): "tension" (encolhido positivo, esticado negativo), "tension_squash" e "tension_stretch" (0 a 1), para rugas e desgaste com o node Atributo no material. Força, Suavizar e grupo de vértices. Use depois dos deformadores (Armature, Nonlinear...): a malha precisa chegar com os vértices do objeto. Fica em Editar. |
- Adicionar modificador abre o menu agrupado do Blender. Cada painel tem os botões Modo Edição, Viewport e Render, o menu (Aplicar, Duplicar, Copiar para os selecionados, Mover para o topo/fim) e o X. Armature, Mesh Sequence Cache e Weighted Normal também entram na pilha.
- Com o mouse sobre um painel: {key:MOD_APPLY} aplica, {key:PROPS_CON_DUPLICATE} duplica, {key:MOD_DELETE} remove, {key:MOD_COPY} copia e {key:MOD_PASTE} cola (também em outro objeto).
- Desligar no render: o F12 usa os níveis do render da Subdivisão e ignora o que está desligado nele.
- Vincos e pesos do chanfro ficam nas arestas: {key:EDGE_MENU} > Vinco / Peso do chanfro no Modo Edição.
- Rápido em malhas grandes: cada etapa da pilha guarda o resultado; mudar o 3º modificador não refaz o 1º e o 2º, e mover o objeto (ou a câmera) não reavalia nada. Só o que lê um objeto movido (Boolean, Mirror e Array por objeto) é refeito.
- Exportar FBX, glTF, USD, Alembic, OBJ, PLY e STL: "Aplicar modificadores" (ligado, como no Blender) grava a malha avaliada. O .blend guarda a pilha inteira, e importar um .blend do Blender traz os mesmos modificadores com os ajustes.
> Duplicar um objeto leva a pilha junto; um cortador de Boolean duplicado com o alvo continua cortando a cópia.
- Arraste a alça de pontinhos à direita do cabeçalho para mudar a ordem do modificador na pilha.
- On Cage (o primeiro botão do cabeçalho, nos modificadores que guardam os vértices da entrada: Subdivision, Mirror, Array, Solidify, Displace, Triangulate, Armature, Shrinkwrap, Lattice, Nonlinear, Cluster, Soft Mod, Delta Mush, Wire, Proximity Wrap): no Modo Edição os vértices, arestas e faces aparecem e são selecionados sobre o resultado do modificador, como no Blender. Liga o Modo Edição junto; um modificador antes que não guarda os vértices (Bevel, Boolean) desliga a jaula.
- Os campos numéricos têm as setas < > do Blender nas pontas (com o mouse em cima): um clique soma ou tira um passo (inteiros de 1 em 1).
- Só na seleção (como a seleção de subobjeto que sobe a pilha no 3ds Max): os deformadores da pilha (Displace, Shrinkwrap, Lattice, Surface/Mesh Deform e os de estúdio) e o Bevel podem agir só num grupo de vértices, escolhido no fim do painel; o deslocamento de cada vértice segue o peso dele no grupo (o Bevel chanfra só as arestas com as duas pontas no grupo) e <-> inverte. "Usar a seleção do Modo Edição" grava os vértices selecionados no grupo do modificador (criado com o nome do modificador e " Sel"). O Armature e a Subdivisão não têm essa opção.
- Modificador instanciado (3ds Max): no menu do painel, "Copiar como instância para os selecionados" põe o mesmo modificador nas outras malhas selecionadas, com os ajustes compartilhados: mudar um muda todos (o nome, os botões de Modo Edição/Viewport/Render e a seleção ficam de cada objeto). "Tornar único" tira um da instância. Duplicar, Copiar e Copiar para os selecionados fazem cópias independentes; simulações (Tecido, Corpo macio, Corda...) e os modificadores com vínculo por objeto (Cluster, Soft Mod, Proximity Wrap) não viram instância. A seleção e as instâncias vão no .tlend.
@see booleans weighted-normal smooth-shading

## Booleanos e corte desenhado {#booleans}
@tags booleano boolean bool tool boxcutter corte desenhado diferenca uniao intersecao fatiar slice embutir inset cortador hard surface
Objeto > Booleano junta o Bool Tool e um corte desenhado como o do BoxCutter. O objeto ativo é o alvo e os outros selecionados são os cortadores.
| Comando | Atalho | O que faz |
|---|---|---|
| Diferença / União / Interseção / Fatiar (pincel) | {key:BOOL_DIFFERENCE}, {key:BOOL_UNION}, {key:BOOL_INTERSECT}, {key:BOOL_SLICE} | Põe um modificador Boolean no alvo; os cortadores ficam em aramado e fora do render, editáveis. |
| Diferença / União / Interseção / Fatiar (automático) | {key:BOOL_AUTO_DIFFERENCE}, {key:BOOL_AUTO_UNION}, {key:BOOL_AUTO_INTERSECT}, {key:BOOL_AUTO_SLICE} | Corta e aplica na hora; os cortadores são apagados. |
| Corte desenhado | {key:BOXCUT} | Desenha o corte na superfície. |
- Corte desenhado: clique na superfície (o plano do corte), arraste o retângulo ou o círculo (no polígono, um clique por ponto e Enter), depois mova o mouse para dar a profundidade e clique. Tab troca o modo (Diferença, União, Fatiar, Embutir), 1/2/3 a forma, Ctrl encaixa, clique direito cancela.
- O cortador vira um objeto filho do alvo: mova, gire ou edite e o corte acompanha. Durante a profundidade o corte usa o solver Rápido e, ao soltar, o Exato.
- Fatiar duplica o alvo com uma Interseção (a fatia sai como objeto próprio); Embutir dá espessura ao cortador (Solidify).
- O solver Exato usa aritmética exata nas interseções e só passa pelo corte as faces perto do cortador: numa malha de 1 milhão de triângulos com um cortador pequeno, ~0,1 s.
@see modifiers

## Parentesco {#parenting}
@tags pai filho ctrl p alt p hierarquia
Selecione os filhos e por último o pai (o ativo) e aperte {key:PARENT_SET}:
- Objeto: o filho segue o pai, mantendo a posição atual.
- Objeto (manter transformação) e Objeto (sem inverso).
- Osso: o filho segue o osso ativo da armature.
- Deformar com armature: com grupos vazios, pesos de envelope ou pesos automáticos (veja Skinning).
{key:PARENT_CLEAR} limpa o pai (ou mantém a transformação, ou só limpa o inverso). Também dá para definir o pai arrastando no Outliner. Ciclos são recusados.
@see skinning outliner

## Luzes {#lights}
@tags luz pontual sol holofote spot area potencia watts sombra
As luzes seguem as convenções do Cycles, então a mesma cena fica com o mesmo brilho:
- Pontual e Holofote: potência em W; o raio deixa as sombras suaves. O holofote tem ângulo e suavidade do cone.
- Sol: intensidade em W/m²; só a direção importa, e o ângulo suaviza as sombras.
- Área: quadrado, retângulo, disco ou elipse, emitindo só pela frente (-Z local).
Malhas com material emissivo também iluminam a cena. As luzes não aparecem nos raios de câmera, como no Blender.
@see render-engines shader-editor

## Mesclar vértices e malhas {#merge}
@tags mesclar merge juntar soldar weld solda alvo target remover duplicados remove doubles distância centro cursor colapsar primeiro último auto merge unir join ctrl j costura seam bordas
No Modo Edição, {key:MERGE_MENU} abre o menu Mesclar (também em Malha > Mesclar e no menu de contexto):
| Item | O que faz |
|---|---|
| No centro | Os vértices selecionados viram um só, na média deles. |
| No cursor | Um só, no cursor 3D. |
| Colapsar | Cada ilha de arestas selecionadas vira um vértice no centro dela. |
| No primeiro / No último | Um só, onde está o primeiro (ou o último) vértice clicado. Precisa de vértices selecionados com cliques (o histórico de seleção). |
| Por distância | Junta os vértices selecionados mais perto que a distância (o Merge by Distance do Blender: mesmos sobreviventes, no meio de cada grupo). |
| Por distância (interativo) | O mesmo como ferramenta ({key:MERGE_DISTANCE}): mover o mouse para a direita aumenta a distância (Shift: fino; roda: escala; Ctrl: 1-2-5), cada vértice que vai se juntar aparece ligado ao destino e o cabeçalho mostra "N vértices → M". U alterna Não selecionados, C alterna No meio; clique ou Enter confirma, Esc cancela. |
| Solda no alvo | Arraste um vértice até outro (no modo aresta, uma aresta até outra) e solte: ele se junta no alvo, que fica onde está ({key:TARGET_WELD}). Continua ativa até Esc ou clique direito; a navegação funciona no meio. |
Faces que ficam com menos de 3 cantos, ou que viram cópia de outra, somem, como no Blender; arestas sem face ficam como arestas soltas. Depois de cada operação, o painel no canto inferior esquerdo da vista (Ajustar última operação) muda o tipo e as opções e refaz:
- UVs: Manter (cada canto com a sua, o padrão do Blender), Média (a opção UVs do Blender) ou Corrigir (cada canto lê o mapa UV da própria face no lugar novo: as seams continuam).
- Média dos pesos (os grupos de vértices ficam com a média; o Blender mantém os do sobrevivente), Arestas vivas (uma costura entre faces sombreadas separadas fica viva), Marcar seams (as arestas soldadas viram seams), Não selecionados (juntar também nos não selecionados).
Auto Merge: o botão no canto superior direito do cabeçalho do Modo Edição (e Mesclar > Auto Merge). Depois de mover, girar ou escalar, os vértices selecionados se juntam aos que ficarem perto (distância no menu do botão). Com Dividir arestas e faces, um vértice que cai sobre uma aresta a divide e uma aresta que cruza uma face a corta. Fica salvo na cena.
No Modo Objeto, {key:JOIN} (Unir) junta as malhas selecionadas na ativa, como no Blender: os vértices no espaço da ativa, materiais acrescentados aos slots (um objeto sem materiais traz um slot vazio), mapas UV e grupos por nome, os filhos passam para a ativa. No painel, Soldar bordas solda as bordas abertas que se encostam. Mesclar malhas ({key:MERGE_MESHES}) faz o mesmo com prévia: as costuras que vão ser soldadas aparecem ligadas; B alterna Só bordas, N limita pelo ângulo da normal (não solda superfícies de costas), S marca seams, C solda no meio.
> Tudo roda em paralelo: juntar por distância uma malha de 1 milhão de vértices leva perto de 0,2 s, e a prévia do modo interativo atualiza a cada quadro.
@see edit-mode smooth-shading

## Retopologia {#retopology}
@tags retopo retopologia quad draw poly build polypen polystrips faixas contornos contours traços strokes remendo patches tweak relaxar guias alvo high poly low poly overlay projetar superficie espelho simetria retopoflow topogun 3d coat
A aba Retopology (no alto, depois de Hard Surface) é para refazer a malha de um modelo denso (uma escultura, um scan) com quads limpos. Selecione o modelo e abra a aba: ele vira o **alvo**. **Nova malha de retopo** (no painel Retopologia, à direita da vista) cria um objeto vazio sobre o alvo, já no Modo Edição, e liga a ferramenta Desenhar. Tudo o que você cria ou move cai na superfície do alvo (ou de qualquer objeto visível, com Desenhar em todos os objetos visíveis).
- **Overlay de retopologia**: a malha editada aparece por cima do alvo, com faces translúcidas (Opacidade) e puxada para a câmera (Deslocamento), como o overlay Retopology do Blender.
- **Projetar na superfície**: mover com {key:GRAB}, {key:ROTATE} ou {key:SCALE} mantém os vértices sobre o alvo (o Face Project do Blender). **Espelho X** mantém os vértices perto de X = 0 sobre o plano e põe um modificador Mirror com recorte na malha.
| Ferramenta | Como usar |
|---|---|
| Desenhar quads | Clique na superfície: um ponto, ligado ao anterior. Perto de uma borda: a prévia ciano mostra o quad que o clique estende até o mouse (os cantos soldam em vértices próximos). Shift+clique: o quad (ou triângulo) dos pontos em volta. Ctrl+clique numa aresta: insere um loop. Ctrl+Shift+clique: apaga o vértice ou a face. Arraste um vértice: ele anda na superfície e solda se cair sobre outro. Shift+arrastar: relaxa. |
| Faixas (PolyStrips) | Arraste: uma faixa de quads segue o traço, da largura do círculo; as pontas soldam numa faixa que já existe. |
| Contornos | Arraste atravessando uma parte cilíndrica (braço, perna, dedo): um anel em volta dela. Com um anel selecionado, o próximo se liga a ele com quads. Ctrl+roda: vértices do anel. |
| Traços (Strokes) | Sem nada selecionado o traço vira uma corrente de vértices; com uma corrente ou borda selecionada, faz a grade de quads até o novo traço (a borda nova fica selecionada para o próximo). |
| Ajustar / Relaxar | Pincéis: arrastam ou espaçam por igual os vértices sob o círculo, sempre na superfície. |
| Remendo (Patches) | Fecha o loop de borda selecionado com quads: grade quando os 4 lados opostos são iguais, senão anéis e uma escada (um triângulo se a contagem for ímpar). |
| Projetar / Relaxar a seleção | Levam a seleção (ou tudo) para a superfície, ou a relaxam sobre ela. |
- Os tamanhos (raio do pincel, largura da faixa, espaçamento do traço, solda) são em pixels da tela: o tamanho no mundo segue o zoom. Esc sai da ferramenta (voltam as ferramentas comuns do Modo Edição).
> Inspirado nas ferramentas preferidas de quem faz retopo: Poly Build e o overlay Retopology do Blender, RetopoFlow (Contours, PolyStrips, Strokes, Patches, PolyPen, Tweak, Relax), Quad Draw do Maya (Auto-weld, Shift para preencher, Ctrl para loops), TopoGun e o 3D-Coat.
@see auto-retopology hard-surface edit-mode merge

## Retopologia automática {#auto-retopology}
@tags retopologia automatica remesh quadriflow instant meshes zremesher quad remesher quads guias densidade adaptativa arestas vivas simetria materiais seams
**Retopologizar** (no painel Retopologia ou na barra da aba) faz uma malha nova só de quads sobre o alvo, em segundo plano: o aviso no canto mostra o progresso e pode cancelar. O resultado vira o objeto "<alvo>_auto" e o painel mostra o relatório: faces, porcentagem de quads, vértices irregulares (valência diferente de 4), desvio dos ângulos retos e distância ao alvo.
- **Faces alvo**: quantas faces o resultado deve ter (uma segunda passada corrige se errar por mais de 10%).
- **Densidade adaptativa**: 0 deixa os quads do mesmo tamanho; mais faz quads menores onde a superfície curva.
- **Só quads**: desligado, sobram alguns triângulos e pentágonos (quad dominante), com menos vértices irregulares.
- **Detectar arestas vivas** (e o Ângulo), **Manter as bordas**, **Respeitar seams** e **Respeitar materiais**: essas linhas viram loops de arestas no resultado (os cantos ficam presos).
- **Simetria** X, Y e Z: o resultado sai espelhado no eixo do objeto.
- **Seguir a curvatura**: o fluxo das arestas acompanha as direções de curvatura (em volta de braços e cilindros).
- **Guias**: com a ferramenta Guias, desenhe curvas sobre o alvo; o fluxo das arestas segue as curvas (como as do ZRemesher). Força das guias regula o quanto. Desfazer guia e Limpar estão no painel; as guias ficam no arquivo.
- **Suavização**: passadas de relaxamento do resultado sobre a superfície.
> O método é o do Instant Meshes / QuadriFlow: campos de direções e de posições suavizados numa hierarquia, a grade de quads tirada deles, pares de triângulos e pentágonos desfeitos, uma divisão Catmull-Clark para ficar só com quads e o relaxamento final. Roda em todos os núcleos: uma escultura de 1 milhão de triângulos leva poucos segundos.
@see retopology
# Sculpt {#sculpt}
Esculpir malhas como argila digital: os pincéis do Blender 5.x, máscaras, face sets, remesh por voxels (o DynaMesh do ZBrush), topologia dinâmica e níveis de multires, rápidos em malhas de milhões de triângulos.

## Modo Sculpt e a aba Sculpting {#sculpt-mode}
@tags sculpt esculpir escultura zbrush modo aba sculpting pincel caneta pressao tablet
Com uma malha ativa, escolha Modo Sculpt no seletor de modo do cabeçalho, em Objeto > Modo Sculpt ou na roda de modos de {key:MODE_POSE_TOGGLE}. A aba Sculpting entra no modo sozinha.
- Arraste com o botão esquerdo para esculpir. Ctrl inverte o pincel (afunda em vez de levantar) e Shift suaviza com o tamanho do pincel atual.
- {key:SCULPT_RADIUS} muda o raio e {key:SCULPT_STRENGTH} a força: mova o mouse e clique (botão direito cancela).
- A navegação continua igual: botão do meio orbita, Shift desloca, a roda dá zoom.
- Com uma caneta (Windows Ink) a pressão muda o raio e a força; ligue ou desligue nos botões ao lado do raio e da força.
- A barra de ferramentas à esquerda tem todos os pincéis, os gestos e o filtro de malha. O painel lateral ({key:SIDEBAR}) mostra os ajustes do pincel, da simetria, do remesh e do multires.
- Simetria X/Y/Z no cabeçalho (X ligada por padrão, como no Blender) e simetria radial no painel.
- Cada traço é um passo de desfazer, que guarda só as partes da malha que mudaram.
@keymap SCULPT
@see sculpt-brushes sculpt-mask sculpt-remesh

## Pincéis {#sculpt-brushes}
@tags pincel desenhar argila clay strips camada inflar vinco crease suavizar achatar raspar beliscar agarrar grab cobra snake hook polegar pose girar tecido cloth borda boundary
| Pincel | O que faz |
|---|---|
| Desenhar / Desenhar nítido | Levanta (ou afunda) a superfície; o nítido faz cortes e dobras finas. |
| Argila / Tiras de argila / Polegar de argila | Acrescenta argila em camadas planas; as tiras são o pincel mais usado para dar volume (ponta quadrada, como no Blender 5.x: Somar levanta, Ctrl ou Subtrair cava). |
| Camada | Uma camada de altura fixa que não passa da altura no mesmo traço. |
| Inflar / Bolha | Infla ao longo das normais; a bolha faz formas esféricas. |
| Vinco | Afunda e belisca ao mesmo tempo: dobras de pele e roupa. |
| Suavizar | Suaviza (também com Shift em qualquer pincel). |
| Achatar / Preencher / Raspar / Raspar em planos | Levam a superfície ao plano médio, enchem os vales, raspam os picos ou cortam arestas duras. |
| Beliscar | Puxa os vértices para o centro: arestas vivas. |
| Agarrar / Deformação elástica / Gancho de cobra / Polegar / Empurrar / Girar | Movem partes da malha: agarrar arrasta, o elástico preserva o volume, o gancho puxa chifres e tentáculos. |
| Pose | Posa a parte da malha a partir do ponto clicado, como um osso. |
| Deslizar / relaxar, Mover topológico | Deslizam vértices na superfície ou arrastam só a parte ligada. |
| Borda | Deforma as bordas abertas da malha. |
| Tecido | Simula tecido sob o pincel: dobras e arrastos. |
| Simplificar | Junta triângulos com a topologia dinâmica. |
| Máscara / Desenhar face sets | Pintam a máscara ou um face set novo. |
| Apagar / Espalhar deslocamento | Trabalham no detalhe dos níveis de multires. |
Atalhos dos mais usados: {key:SCULPT_DRAW} Desenhar, {key:SCULPT_CLAY_STRIPS} Tiras de argila, {key:SCULPT_GRAB} Agarrar, {key:SCULPT_SMOOTH} Suavizar, {key:SCULPT_MASK} Máscara.
@see sculpt-stroke sculpt-mode

## Traço, queda e textura {#sculpt-stroke}
@tags traco espacamento estabilizar aerografo ancorado linha queda falloff curva textura alfa mascara automatica
No painel lateral:
- Traço: Espaçado (uma pincelada a cada porcentagem do diâmetro), Pontos, Arrastar ponto, Aerógrafo, Ancorado (o raio segue a distância ao primeiro ponto) e Linha. Estabilizar o traço deixa a pincelada atrás do mouse, para linhas limpas.
- Queda: as curvas do Blender (Suave, Esfera, Aguda, Constante...) ou uma Personalizada, com os pontos arrastáveis; Dureza começa a queda mais longe do centro.
- Textura (alfa): uma imagem PNG/JPEG ou um ruído, anéis ou pontos, mapeados no plano da vista, da área, repetidos ou aleatórios.
- Máscara automática: só a parte ligada, o face set do início, longe das bordas, pela cavidade ou pela normal.
- Raio na cena: o raio em metros em vez de pixels (não muda com o zoom).
@see sculpt-brushes

## Máscara, face sets e visibilidade {#sculpt-mask}
@tags mascara face set polygroup ocultar isolar expandir expand grupo
A máscara protege o que não deve mudar (aparece escura) e os face sets são grupos de faces coloridos, como os polygroups do ZBrush.
- {key:SCULPT_MASK_MENU} abre o menu Máscara: inverter ({key:SCULPT_MASK_INVERT}), limpar ({key:SCULPT_MASK_CLEAR}), suavizar, aguçar, expandir, contrair, contraste, pela cavidade e pelo face set.
- {key:SCULPT_FSET_MENU} abre o menu Face sets: pela máscara ({key:SCULPT_FSET_FROM_MASK}), pelos visíveis, pela seleção do Modo Edição, por partes soltas, normais, materiais, seams ou arestas vivas.
- {key:SCULPT_HIDE_FSET} oculta o face set sob o mouse, {key:SCULPT_ISOLATE_FSET} isola e {key:SCULPT_SHOW_ALL} mostra tudo.
- {key:SCULPT_MASK_EXPAND} e {key:SCULPT_FSET_EXPAND}: a máscara ou o face set crescem pela superfície a partir do mouse; mova o mouse, F troca a queda, Ctrl inverte, clique confirma.
- A opacidade da máscara e dos face sets fica em Sobreposições, no painel.
@see sculpt-tools

## Gestos e filtros {#sculpt-tools}
@tags caixa laco box lasso trim recorte linha projetar filtro malha inflar suavizar escalar esfera aleatorio
As ferramentas de baixo da barra trabalham por formas desenhadas na tela:
- Máscara, Ocultar e Face set em caixa ou em laço ({key:SCULPT_BOX_MASK} é a máscara em caixa). Ctrl ao soltar desfaz o efeito (desmascara, mostra).
- Recorte em caixa ou em laço: um prisma da forma é tirado (ou somado) da malha com o booleano exato.
- Projeção em linha: o lado da linha é achatado até ela.
- Filtro de malha: arraste para os lados para aplicar o filtro na malha inteira (inflar, suavizar, escalar, esfera, aleatório, relaxar, nitidez, realçar detalhes...). A máscara protege.
@see sculpt-mask sculpt-remesh

## Remesh e topologia dinâmica {#sculpt-remesh}
@tags remesh voxel dynamesh dyntopo topologia dinamica detalhe triangulos
- Remesh por voxels ({key:SCULPT_REMESH}): refaz a malha com quads uniformes do tamanho do voxel, mantendo o volume, a máscara e os face sets. {key:SCULPT_VOXEL_SIZE} ajusta o tamanho com o mouse sobre uma grade na superfície. É o DynaMesh do ZBrush: depois de esticar muito a malha, um remesh distribui os polígonos de novo.
- Topologia dinâmica ({key:SCULPT_DYNTOPO}): o pincel divide as arestas longas e junta as curtas enquanto esculpe, então o detalhe aparece onde você pinta. O detalhe é relativo à tela (pixels), constante (em metros) ou pelo tamanho do pincel; {key:SCULPT_DETAIL_SIZE} ajusta com o mouse. Preencher detalhe leva a malha inteira ao detalhe constante.
- A topologia dinâmica triangula a malha e não funciona com shape keys nem multires.
@see sculpt-multires

## Multires {#sculpt-multires}
@tags multires subdivisao niveis zbrush subdiv reconstruir detalhe
Os níveis de subdivisão do ZBrush e o modificador Multiresolution do Blender: cada nível guarda o seu detalhe.
- Subdividir acrescenta um nível Catmull-Clark (ou Simples, ou Linear) acima do mais alto.
- {key:SCULPT_MULTIRES_DOWN} desce de nível para mudar a forma grande; {key:SCULPT_MULTIRES_UP} sobe de novo com o detalhe guardado.
- Reconstruir subdivisões acha os níveis de baixo de uma malha que já veio subdividida.
- Aplicar à base, Apagar acima, Apagar abaixo e Aplicar o nível atual ficam no painel Multires.
@see sculpt-remesh

## Camadas de escultura {#sculpt-layers}
@tags camadas layers escultura sculpt zbrush 3d layers peso gravar rec juntar
Como as 3D Layers do ZBrush: cada camada guarda o que se esculpiu nela, e o peso dela diz quanto disso aparece.
- Painel Camadas de escultura (barra lateral do Modo Sculpt): Nova camada cria uma camada e já grava nela; os traços seguintes vão para ela.
- Em cada linha: a caixa liga ou desliga a camada (desligada, a forma volta a ser a de antes dela), REC escolhe a camada que grava (clique de novo para esculpir a malha por baixo das camadas) e o controle muda o peso de 0 a 1 (digitando, de -10 a 10).
- Juntar à malha deixa a forma da camada na malha e tira a camada da lista; Apagar tira a camada e a forma dela.
- O desfazer volta os pesos e a forma juntos. As camadas vão no .tlend; mudar a contagem de vértices (topologia dinâmica, remesh) as descarta.
@see sculpt-multires

## Polypaint e conjuntos de seleção {#sculpt-polypaint}
@tags polypaint pintar cor vertice sculpt zbrush conjunto selecao selection sets visiveis mascara
Como o Polypaint e os conjuntos de seleção do ZBrush.
- O pincel Pintar (Polypaint), na barra de pincéis do Modo Sculpt, pinta a cor por vértice sobre a escultura com a Cor do painel do pincel, o raio, a força e a queda dos outros pincéis; Ctrl volta ao branco. Ele pinta o atributo de cor ativo quando ele é por vértice; senão cria o atributo "Color" (branco) e o deixa ativo. A forma não muda.
- Sobreposições > Mostrar a cor (Polypaint) mostra a cor na escultura (ligado sozinho ao escolher o pincel Pintar). Fora do Sculpt a cor aparece como qualquer atributo de cor (Vertex Paint, node Atributo de cor).
- Conjuntos de seleção: oculte o que não interessa (gestos e menus de visibilidade), dê um nome e use Guardar os visíveis. Depois, Mostrar volta a deixar visíveis só aquelas faces e Mascarar o resto mascara tudo fora delas. Cada conjunto é um atributo de face "selset_<nome>", então vai no desfazer e no .tlend.
@see sculpt-mask

# UV e texturas {#uv}
Desembrulhar malhas para aplicar texturas.

## Seams e desembrulhar {#uv-unwrap}
@tags uv seam costura desembrulhar unwrap projecao menu u
No Modo Edição, selecione as faces e aperte {key:UV_MENU}:
- Desembrulhar: abre a malha pelas seams (LSCM conformal, ou com menos estique). As opções ficam no submenu.
- Desembrulhar automático: escolhe as seams sozinho (veja o próximo tópico).
- Projeção UV inteligente: o Smart UV Project do Blender, por ângulo.
- Projeções cúbica, cilíndrica, esférica e da vista; Redefinir UVs.
- Seams das ilhas: marca as seams nas bordas das ilhas atuais.
{key:EDGE_MENU} marca e limpa seams nas arestas selecionadas (desenhadas em vermelho). Cada operação é um passo de desfazer, e a barra de status mostra ilhas, seams, distorção e tempo.
@see uv-auto uv-editor uv-maps

## Mapas UV {#uv-maps}
@tags mapa uv uvmap adicionar remover sem uv seam marcar limpar
Propriedades > Dados > Mapas UV mostra o mapa UV da malha (um por malha, "UVMap" por padrão; duplo clique renomeia):
- Remover (lixeira): a malha fica sem mapa UV. As UVs, os pins e a seleção de UV saem; as seams continuam na malha. O render e a vista Textura usam UV zero, os exportadores (FBX, glTF, USD, Alembic, OBJ, PLY, .blend) não gravam UVs e o Editor de UV avisa que não há mapa.
- Adicionar (+): cria o mapa com cada face no quadrado inteiro, como o Blender. Desembrulhar ({key:UV_MENU}) numa malha sem mapa também cria um.
- Marcar seam / Limpar seam: no menu {key:UV_MENU}, no {key:EDGE_MENU}, no menu de contexto do Modo Edição (arestas selecionadas) e no menu UV do Editor de UV (as arestas UV com os dois cantos selecionados), junto de Seams das ilhas.
@see uv-unwrap uv-editor

## Desembrulhar automático {#uv-auto}
@tags automatico seams inteligente distorcao
O Desembrulhar automático corta a malha em ilhas limpas: as seams seguem os edge loops, ficam escondidas (atrás e embaixo, em vincos) e as bordas saem retas. Cada ilha só é aceita se abrir sem dobras, sem sobreposição e com distorção abaixo do limite.
Opções (submenu do automático): ângulo de vinco, distorção máxima, margem, manter as seams que você já marcou e endireitar grades de quads. Funciona só nas faces selecionadas.
> Marque algumas seams à mão nos lugares que importam e ligue "Manter seams marcadas": o automático completa o resto.
@see uv-unwrap

## Editor de UV {#uv-editor}
@tags editor uv ilha pin empacotar estique selecao
O espaço de trabalho UV Editing mostra o Editor de UV ao lado da vista 3D (entra no Modo Edição). Ele mostra as faces selecionadas na vista.
| Atalho | Ação |
|---|---|
| Roda / botão do meio | Zoom / pan. {key:UVE_FRAME_ALL} enquadra o quadrado 0–1, {key:UVE_FRAME_SELECTED} a seleção. |
| Clique / arrastar | Seleciona / caixa (Shift soma, Ctrl tira). |
| {key:UVE_GRAB} / {key:UVE_ROTATE} / {key:UVE_SCALE} | Transforma (X/Y restringem, Ctrl encaixa). |
| {key:UVE_SELECT_LINKED_PICK} / {key:UVE_SELECT_LINKED} | Seleciona a ilha sob o mouse / as ilhas ligadas. |
| {key:UVE_PIN} / {key:UVE_UNPIN} | Fixa / solta (pins seguram a ilha no próximo desembrulhar). |
| {key:UVE_PACK} | Empacota as ilhas. |
| {key:UVE_AVERAGE} | Iguala a escala das ilhas. |
| {key:UVE_MINIMIZE} | Minimiza o estique. |
| {key:UVE_UNWRAP_MENU} | Menu desembrulhar. |
O cabeçalho tem os modos de seleção (vértice, aresta, face, ilha), o menu Imagem (fundo sem imagem, imagem do material, Grade UV ou a imagem escolhida; Usar no material do objeto ativo) e a exibição do estique por área ou ângulo.
O seletor de imagem do cabeçalho, como no Blender, escolhe qualquer imagem da cena (seta com a lista e busca), cria uma nova ou abre um arquivo. A imagem escolhida fica presa no editor e o material não muda; para ligá-la ao node Image Texture do material, use Imagem > Usar no material do objeto ativo.
- Live Unwrap (menu UV > Live Unwrap): com a opção ligada, mover, girar ou escalar um UV fixado (pin) desembrulha de novo a ilha dele na hora, com os pinos onde estão; as ilhas sem pino e as que não tiveram pino movido ficam como estavam. Soltar confirma (um passo de desfazer); botão direito ou Esc devolve a ilha inteira. Fixe dois ou mais pontos e arraste um para esticar, girar ou endireitar a ilha.
- Mais atalhos iguais aos do Blender: {key:UVE_MARK_SEAM} marca seam nas arestas selecionadas, {key:UVE_SELECT_PINNED} seleciona os UVs fixados, {key:UVE_DESELECT_LINKED_PICK} desmarca a ilha sob o mouse, {key:UVE_MODE_VERTEX} / {key:UVE_MODE_EDGE} / {key:UVE_MODE_FACE} / {key:UVE_MODE_ISLAND} trocam o modo de seleção, {key:UVE_MERGE_MENU} abre Mesclar (No centro), {key:UVE_ALIGN_MENU} Alinhar e {key:UVE_MIRROR_MENU} Espelhar.
@see uv-unwrap texture-view image-editor

## Ver texturas na viewport {#texture-view}
@tags textura grade uv solido cor
No sombreamento Sólido, o popover Cor (seta ao lado dos botões de sombreamento) escolhe:
- Objeto: a cor do objeto.
- Textura: a imagem do material (o node Image Texture ativo); sem imagem, a cor do material; arquivo que falta aparece em magenta.
- Grade UV: um xadrez com rótulos A1–H8 para conferir estique e orientação das ilhas.
Cada vista 3D tem o seu ajuste.
@see viewport-shading uv-editor

## Editor de imagem e lista de imagens {#image-editor}
@tags imagem textura biblioteca lista nova abrir gerada grade canal alfa pixel
@keymap IMAGE
A cena guarda uma lista de imagens (como o bpy.data.images do Blender): toda imagem usada por um node Image Texture entra sozinha (também as que os importadores trazem), e as abertas ou criadas aqui também. Cada imagem tem nome único (brick.png, brick.png.001), arquivo, espaço de cor e o número de usuários (nodes que a usam).
O Editor de imagem (escolha no botão de editor de qualquer área ou em Janela > Nova janela flutuante) mostra uma imagem da lista:
- O seletor do cabeçalho: a seta abre a lista com busca e miniaturas; o campo renomeia a imagem; os botões criam uma Nova imagem, Abrem um arquivo (PNG ou JPEG) ou tiram a imagem do editor (X).
- Nova imagem, como no Blender: nome, largura, altura, cor, alfa e tipo gerado (Vazia, Grade UV, Grade de cores). Imagens geradas não têm arquivo e são salvas na cena; Imagem > Salvar como PNG grava a imagem e passa a usar o arquivo.
- Canais: cor e alfa (sobre um xadrez), só a cor, só o alfa ou um canal.
- O rodapé mostra o tamanho, o zoom e o pixel sob o mouse (X da esquerda, Y de baixo, RGBA).
- Imagem > Substituir troca o arquivo (os nodes seguem), Recarregar lê de novo, Usar no material do objeto ativo põe a imagem no node Image Texture ativo, Excluir imagem tira dos nodes, Excluir imagens sem uso limpa a lista.
- O painel lateral ({key:IME_SIDEBAR}) mostra nome, origem, arquivo, espaço de cor (vale para todos os nodes da imagem), usuários e resolução.
@see image-textures uv-editor texture-view udim

## Formatos de imagem {#image-formats}
@tags abrir formatos png jpeg tga targa bmp tiff tif psd photoshop dds bc7 bc6h dxt webp jpeg 2000 jp2 j2k exr openexr dwaa b44 pxr24 hdr radiance dpx cineon iris sgi avif heif gif
As imagens abrem nos mesmos formatos do Blender, por leitores do próprio Tlender (sem bibliotecas), em todo lugar que pede uma imagem: o node Textura de imagem, o Editor de imagem, as referências, a texturização, os gobos e as sequências.
| Formato | O que lê |
|---|---|
| PNG, JPEG | todas as profundidades, paleta, PNG de 16 bits |
| Targa, BMP, Iris / SGI | com e sem RLE, 8 e 16 bits, cinza, paleta, alfa |
| TIFF | sem compressão, LZW, Deflate, PackBits, JPEG; preditores; 8, 16 e 32 bits, float; tiles; CMYK |
| Photoshop (PSD, PSB) | a imagem composta (8, 16 e 32 bits; RLE) |
| DDS | BC1 a BC7 (BC6H em float), sem compressão; a primeira face e o primeiro mipmap |
| WebP | com perdas (VP8) e sem perdas (VP8L), com alfa; o primeiro quadro de uma animação |
| JPEG 2000 (JP2, J2K) | Parte 1 inteira: tiles, camadas, precincts, 5/3 e 9/7, RCT/ICT, sYCC, paleta |
| OpenEXR | scanline e tiles, várias partes e camadas; NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA e DWAB |
| Radiance HDR, DPX, Cineon | em float, como o Blender os mostra |
| AVIF, HEIF, GIF, ICO, JPEG XR | pelos codecs do Windows (AVIF e HEIF pedem as extensões HEIF e AV1 da Microsoft Store) |
- Os diálogos de abrir mostram todas essas extensões.
- Imagens de 16 bits inteiros viram 8 bits; EXR, HDR, TIFF float, DPX, Cineon e BC6H ficam em float (luz da cena).
> Os pixels são conferidos contra os que o Blender 5.1 e o OpenImageIO dele leem dos mesmos arquivos.
@see image-editor image-textures udim

## Imagens UDIM (tiles) {#udim}
@tags udim tile tiles uvtile 1001 textura grade empacotar
Uma imagem UDIM (origem Tiles UDIM, como no Blender) é um conjunto de imagens, uma por tile: o tile 1001 cobre as UVs de 0 a 1, o 1002 de 1 a 2 em U, o 1011 de 1 a 2 em V (número = 1001 + coluna + 10 × linha; até 10 colunas e 1000 tiles). O caminho tem um marcador no lugar do número: nome.<UDIM>.png (1001, 1002...) ou nome_<UVTILE>.png (u1_v1, u2_v1...).
- Abrir um arquivo como pele.1001.png detecta os outros tiles da pasta e cria a imagem pele.<UDIM>.png, como no Blender (um arquivo com número fora de 1001–2000 na pasta desliga a detecção).
- Nova imagem com Em tiles (UDIM) cria uma imagem gerada só com o tile 1001.
- No Editor de imagem, os tiles aparecem lado a lado na posição das UVs, com o número (ou o rótulo) de cada um; o rodapé diz o tile e o pixel sob o mouse. No painel lateral ({key:IME_SIDEBAR}): Origem troca entre Imagem única e Tiles UDIM, e o painel Tiles UDIM lista os tiles (clique escolhe o ativo), adiciona (número, quantidade, rótulo e preenchimento: Vazia, Grade UV ou Grade de cores, cor, tamanho), remove, preenche o tile ativo e edita o rótulo.
- Imagem > Salvar como PNG grava um arquivo por tile (nome.1001.png, nome.1002.png...); um nome sem número ganha .<UDIM>.
- No render (CPU e GPU) o Image Texture lê o tile sob as UVs com a interpolação e a extensão dentro do tile, como o Cycles: fora dos tiles da imagem sai magenta; UVs entre -1 e 0 leem a primeira coluna/linha (o Cycles trunca).
- A viewport com a cor Textura e a viewport renderizada mostram todos os tiles.
- No Editor de UV, cada tile da imagem aparece no seu quadrado, com a borda e o número (o tile ativo em destaque). Sem imagem UDIM, Exibir > Grade UDIM mostra uma grade de colunas × linhas. UV > Empacotar em: UDIM mais próximo (o tile mais perto do centro das ilhas) ou UDIM ativo.
- Formatos: o .blend importa e exporta a lista de tiles e os rótulos (tiles empacotados são gravados ao lado do arquivo); o USD lê e grava <UDIM> no caminho da textura (no .usdz vai um arquivo por tile); FBX, glTF e OBJ usam o tile 1001.
@see image-editor uv-editor image-textures

## Vídeos e sequências de imagens {#video-images}
@tags vídeo filme movie mp4 mov avi mkv sequência quadros frames offset deslocamento ciclar referência fundo background empty imagem rotoscopia
Uma imagem pode ser um vídeo ou uma sequência de imagens (Origem Vídeo / Sequência de imagens, como no Blender): o quadro mostrado segue a linha do tempo na viewport (Sólido com a cor Textura, Prévia do material, Renderizado), no Editor de imagem e no render (F12, Ctrl+F12 renderiza o quadro certo de cada quadro da animação).
- Abrir (no seletor de imagem, no node Image Texture ou no Editor de imagem) aceita vídeos (MP4, MOV, AVI, MKV, WebM... o que o Windows decodificar: H.264, H.265, Motion JPEG...) e o 1º arquivo de uma sequência (shot_0001.png com os vizinhos numerados na pasta vira Sequência de imagens). PNG, JPEG, EXR e HDR servem de quadros.
- Quadros, Quadro inicial, Deslocamento, Ciclar e Atualizar sozinho (o painel do node do Blender): o quadro da cena Quadro inicial mostra o quadro 1 do vídeo; Deslocamento soma ao número do quadro; Ciclar repete os Quadros. Igualar ao vídeo / à sequência põe os quadros do arquivo.
- Numa sequência com lacunas, um número que falta mostra o arquivo anterior.
- Os quadros são decodificados numa thread por arquivo e guardados num cache (1 GB); durante o play os próximos quadros já vêm decodificados, e arrastar a agulha não trava a interface (a imagem anterior fica até a nova chegar).
- Referências para animar e modelar: Adicionar > Imagem > Referência põe um empty com a imagem ou vídeo alinhado à vista (opacidade, profundidade Padrão / Na frente / Atrás, lado, só na ortográfica ou na perspectiva, só alinhado ao eixo); Fundo fica atrás de tudo e só aparece nas vistas ortográficas alinhadas a ele. Na câmera, Propriedades > Dados > Imagens de fundo mostra imagens ou vídeos vistos pela câmera ({key:VIEW_CAMERA}), atrás ou na frente da cena, com opacidade, ajuste ao quadro (Esticar / Encaixar / Cortar), deslocamento, rotação, escala e espelhar. Cada referência tem os seus Quadros e Deslocamento. As referências não entram no render.
- Formatos: o .tlend guarda a origem e os quadros; o .blend importa e exporta a origem (Movie / Image Sequence), o ImageUser do node, o empty de imagem e as imagens de fundo da câmera.
@see image-editor image-textures camera-view

# Texturização {#texturing}
Pintar as texturas de um modelo em camadas, como no Substance 3D Painter: texture sets por material, canais PBR, camadas de pintura e de preenchimento com máscaras e efeitos, materiais e máscaras inteligentes, e a exportação para os motores de jogo e de render.

## Modo Pintura de textura e a aba Texturing {#texture-paint}
@tags texturizar texturizacao substance painter pintura textura pincel camada canal texture set aba texturing
Com uma malha ativa, a aba Texturing entra no Modo Pintura de textura (também no seletor de modo e na roda de modos de {key:MODE_POSE_TOGGLE}). Na primeira vez o objeto ganha um projeto: um texture set por slot de material (2048 px, os canais do PBR Metálico/Rugosidade) e uma camada de preenchimento embaixo. Os materiais recebem os nodes Image Texture ligados ao Principled BSDF, então o render, a Prévia do material e os exportadores veem a pintura.
- A aba tem a vista 3D e a Vista 2D lado a lado, a Prateleira embaixo e, à direita, as Camadas (com a lista de texture sets) sobre as Propriedades.
- As ferramentas ficam na barra da esquerda: Pintar ({key:TP_TOOL_PAINT}), Apagar ({key:TP_TOOL_ERASER}), Projeção ({key:TP_TOOL_PROJECTION}), Preenchimento de polígonos ({key:TP_TOOL_POLYFILL}), Borrar ({key:TP_TOOL_SMUDGE}), Clonar ({key:TP_TOOL_CLONE}) e o Conta-gotas ({key:TP_TOOL_PICKER}).
- O pincel pinta todos os canais ligados de uma vez (o material do pincel, nas Propriedades) e atravessa as costuras UV sem marcas.
- {key:TP_SIZE} muda o tamanho e {key:TP_FLOW} o fluxo com o mouse; {key:TP_SIZE_DOWN} e {key:TP_SIZE_UP} diminuem e aumentam. Com caneta, a pressão muda o tamanho e/ou o fluxo.
- Shift+clique traça uma linha reta desde o fim do último traço. {key:TP_SYMMETRY} liga a simetria em X.
- {key:TP_CHANNEL_CYCLE} mostra um canal por vez (e volta ao material), {key:TP_MATERIAL_VIEW} volta ao material e {key:TP_MASK_VIEW} mostra a máscara da camada ativa.
- Cada traço é um passo de desfazer, que guarda só os blocos da textura que mudaram.
@keymap TEXPAINT
@see texture-layers texture-shelf texture-export

## Ferramentas e pincéis {#texture-tools}
@tags pincel fluxo opacidade dureza espacamento alpha estencil projecao preenchimento poligono borrar clonar conta-gotas oclusao
- Fluxo é quanto cada toque deposita e a opacidade do traço é o máximo que um traço chega (como no Substance): passar de novo no mesmo traço não escurece além dela.
- Dureza, espaçamento, ângulo (ou seguir o caminho) e as variações de tamanho, fluxo, ângulo e posição ficam nas Propriedades.
- Só o que a vista vê: o pincel não atravessa a malha. Pintar faces de costas e Esmaecer pelo ângulo mudam isso.
- Alpha: o formato do pincel, escolhido na Prateleira (um clique duplo num alpha o põe no pincel).
- Projeção: uma imagem fixa na tela (o estêncil) é pintada na malha; S + arrastar move o estêncil, a escala e a rotação ficam nas Propriedades.
- Preenchimento de polígonos: um clique preenche o triângulo, o polígono, a ilha UV, a parte da malha ou o texture set inteiro.
- Clonar: Ctrl+clique marca a fonte; o traço copia de lá com o mesmo deslocamento.
- Conta-gotas: escolhe para o pincel os valores de todos os canais sob o clique.
@see texture-paint

## Camadas, máscaras e efeitos {#texture-layers}
@tags camada preenchimento pintura pasta instancia mascara efeito gerador filtro niveis selecao cor ancora mistura opacidade
A pilha de camadas de cada texture set, de cima para baixo, como no Substance.
- Camada de pintura ({key:TP_ADD_PAINT_LAYER}): guarda o que é pintado. Camada de preenchimento ({key:TP_ADD_FILL_LAYER}): valores, imagens ou procedurais em todos os canais, com projeção UV, triplanar, planar, esférica ou cilíndrica. Pastas agrupam camadas ({key:TP_GROUP_LAYERS}) e instâncias repetem outra camada.
- Cada canal de cada camada tem o seu modo de mistura (os do Substance: Multiplicar, Sobrepor, Luz suave, Combinar mapas normais...) e a sua opacidade.
- Máscaras: preta (esconde tudo) ou branca (mostra tudo). Clique no ícone da máscara para pintar nela; o branco revela a camada.
- Efeitos no conteúdo ou na máscara: preenchimento, pintura, gerador (desgaste de borda, sujeira, poeira... a partir dos mapas da malha), filtro, níveis, seleção de cor (pelo mapa de ID) e ponto de âncora.
- Arraste as camadas para reordenar (no meio de uma pasta: para dentro dela). O botão direito numa camada cria um material inteligente ou uma máscara inteligente com ela.
- {key:TP_DUPLICATE_LAYER} duplica e {key:TP_DELETE_LAYER} exclui a camada ativa.
- Seleção de cor: Escolher cor na malha e depois um clique pega a cor de ID sob o mouse (Somar cor junta outra); o botão direito na camada tem Adicionar máscara com seleção de cor, que já arma o conta-gotas. Shift+clique no ícone da máscara liga/desliga a máscara e Alt+clique mostra só a máscara. Pastas também têm máscara (a de um material inteligente), pintada como as outras.
@see texture-shelf texture-bake texture-drop

## Prateleira e biblioteca {#texture-shelf}
@tags prateleira biblioteca material inteligente mascara inteligente alpha pincel procedural filtro gerador textura importar
A Prateleira é o Navegador de assets no estilo Shelf, só com os tipos da texturização: materiais, materiais inteligentes, máscaras inteligentes, pincéis, alphas, texturas (as imagens das bibliotecas), geradores, procedurais e filtros, com a biblioteca embutida "Texturização (embutida)" e as suas. Tem busca, categorias e miniaturas feitas em segundo plano.
- As miniaturas dos materiais são como as do Substance: uma esfera de perto para os materiais e um cubo arredondado com um sulco e um rebaixo para os materiais e máscaras inteligentes (o desgaste das quinas e a sujeira das cavidades aparecem), num estúdio de luzes suaves feito por código, com altura, normal, oclusão, rugosidade e metálico nos reflexos. Cada uma leva uns 100 a 300 ms numa thread de trabalho, sem ruído.
- Arraste um item para a lista de camadas ou para a vista 3D, ou dê um clique duplo: um material vira uma camada de preenchimento, um material inteligente uma pasta de camadas, uma máscara inteligente vai para a camada ativa, um alpha ou pincel vai para o pincel, um gerador ou filtro vira um efeito da máscara.
- Importar alpha... põe uma imagem na biblioteca de destino do Navegador de assets (ou na do usuário). Criar material inteligente, Criar máscara inteligente, Salvar como material e Salvar pincel gravam ali também, como assets.
@see texture-layers asset-browser asset-libraries

## Arrastar assets para a malha e IDs {#texture-drop}
@tags arrastar soltar drag drop asset material inteligente id cor selecao mascara ilha uv parte destaque importar pbr zip sbsar spsm
Arrastar um material, um material inteligente ou uma textura da Prateleira (ou do Navegador de assets) para a malha no Modo Pintura de textura aplica no lugar sob o mouse, sem sair do modo, como no Substance. Enquanto arrasta, a região que vai receber fica destacada em laranja e o rótulo ao lado do mouse diz onde ("Soltar em: ...").
- Soltar em (no cabeçalho da vista 3D) escolhe a região: Automático (a cor de ID sob o mouse quando o mapa de ID tem várias cores, senão o texture set), Texture set (o slot de material sob o mouse, que vira o ativo), ID de cor, Ilha UV ou Parte da malha.
- Com ID de cor a camada nova ganha uma máscara com Seleção de cor daquela cor (o "Add mask with color selection" do Substance); com Ilha UV ou Parte da malha, uma máscara preta pintada de branco na região (como o Preenchimento de polígonos).
- Máscaras inteligentes, geradores e filtros vão para a camada ativa; alphas e pincéis para o pincel.
- Materiais inteligentes, máscaras inteligentes e geradores leem os mapas da malha: se o texture set ainda não os tem, eles são assados sozinhos (opção Assar sozinho quando faltar, na janela de bake).
- Importar material... (na Prateleira) traz um material PBR baixado: as imagens dos canais (BaseColor/Albedo/Diffuse, Roughness ou Gloss invertido, Metallic, Normal OpenGL ou DirectX, Height/Displacement, AO, Emissive, Opacity), os mapas empacotados (ORM do Unreal e do Substance, ARM do Poly Haven, MaskMap do Unity), a pasta delas (escolha uma imagem só) ou o .zip do download (ambientCG, Poly Haven, Quixel, texturas exportadas do Substance). O material vai para a biblioteca com as imagens dentro e para o texture set ativo.
- Arquivos .sbsar, .spsm e .spmsk do Substance precisam do Substance Engine (da Adobe), que o Tlender não tem: exporte do Substance as texturas do material e importe a pasta.
@see texture-shelf texture-layers texture-bake

## Vista 2D {#texture-2d-view}
@tags vista 2d uv textura tiles udim pintar plana
A textura do texture set ativo no espaço UV, com o aramado das UVs. Mostra o material (a cor base), um canal ou a máscara, como a vista 3D.
- A roda dá zoom no mouse e o botão do meio desloca; Enquadrar mostra todos os tiles.
- Pintar na Vista 2D pinta direto nos texels (sem oclusão nem simetria).
- Texture sets com tiles UDIM mostram cada tile no seu lugar.
@see texture-paint

## Assar os mapas da malha {#texture-bake}
@tags assar bake mapas malha normal oclusao curvatura posicao espessura id high poly
Texturização > Assar os mapas da malha (ou o botão no painel do texture set) gera os mapas que os geradores, os materiais inteligentes e a seleção de cor usam: normal, normal no espaço do objeto, ID, oclusão de ambiente, curvatura, posição, espessura, altura, normal curvada e opacidade. Um objeto high poly opcional dá os detalhes do normal e da altura. Sem mapas assados os geradores usam valores neutros.
- O estado fica à vista: o botão Assar mapas no cabeçalho da vista 3D (laranja enquanto o texture set não tem mapas), um aviso no alto da vista com Assar agora, um sinal em cada texture set da lista de camadas (confirmação ou aviso, clique para assar) e o painel Mapas da malha nas Propriedades (primeiro da coluna enquanto faltam), com os mapas que existem, a resolução, o high poly e o tempo do último bake.
- A janela escolhe os mapas (Todos/Nenhum; os já assados têm uma marca), a resolução, o antialiasing, os raios de AO, o high poly e se assa só o texture set ativo.
- O bake roda numa thread: a barra de progresso mostra o texture set e o tile em curso, e Esc cancela (os texture sets que terminaram ficam com os mapas novos).
- Resolução: Do texture set (a do texture set, até 4096) ou fixa. Com high poly, Distância frontal e Distância traseira dizem até onde os raios procuram fora e dentro da malha baixa (o Max Frontal / Rear do Substance). Cores do ID: Automático (as cores dos materiais do high poly, ou as partes soltas da própria malha), cor do material, objeto, face set ou parte solta.
- A curvatura pega as quinas vivas da malha também nas costuras UV (o ângulo entre as faces), então o desgaste de borda aparece em peças hard surface assadas sem high poly.
- Gaiola pintada (como a do Substance Painter): com high poly, o campo Gaiola pintada (grupo) aponta um grupo de vértices da malha baixa; onde ele tem peso os raios vão mais longe, até o Alcance da gaiola (4 vezes por padrão) com peso 1. Pintar a gaiola cria o grupo "Gaiola" se faltar e abre o Weight Paint nele.
- Assar de novo quando a malha mudar (Auto Rebake): os mapas são refeitos sozinhos um instante depois que a malha baixa, o high poly, os UVs ou a gaiola mudam (só os texture sets que já tinham mapas).
@see texture-layers

## Transferir para outro mapa UV {#texture-transfer}
@tags transferir uv mapa refazer layout costura mari pintura camadas
Texturização > Transferir para outro mapa UV passa toda a pintura do projeto (as camadas e as máscaras pintadas de todos os texture sets) do mapa UV atual para outro mapa UV da malha (um atributo de canto de 2 componentes, como os que vêm do USD e do Alembic). O outro mapa vira o mapa UV da malha e o atual fica guardado no lugar dele: transferir de novo volta.
- Cada texel do mapa novo acha o mesmo ponto da superfície no mapa antigo e lê a pintura de lá só com os texels da mesma ilha; perto das bordas a superfície continua por um texel e meio e o resto é espalhado além das ilhas. Assim nenhuma costura nova aparece (o salto numa costura fica menor que a diferença entre dois texels vizinhos).
- Preenchimentos, geradores e filtros acompanham o mapa novo sozinhos. Os mapas da malha assados são do mapa antigo: asse de novo (ou deixe o Auto Rebake ligado). Texture sets UDIM ainda não são transferidos.
@see texture-bake

## Exportar texturas {#texture-export}
@tags exportar texturas predefinicao unreal unity gltf blender arnold redshift vray godot exr empacotar dilatacao udim realengine
Texturização > Exportar texturas ({key:TP_EXPORT}) grava os mapas de todos os texture sets com uma predefinição: PBR Metálico/Rugosidade, Blender, Unreal (canais empacotados), Unity HDRP e URP, glTF, Arnold, Redshift, V-Ray, Especular/Brilho, Godot, EXR linear e os mapas da malha.
- Os nomes seguem o padrão da predefinição ($mesh_$textureSet_BaseColor), com o número do tile UDIM quando há tiles.
- Dilatação estende as cores além das ilhas UV (nenhuma, 8 ou 16 texels, ou infinita) para não aparecerem costuras nos mipmaps.
- A resolução pode ser a do texture set ou outra.
- Rivora Engine (empacotado): a cor base com o alfa, e um RGBA com o X e o Y da normal (OpenGL), a rugosidade e o metálico, o mesmo arranjo que a Rivora Engine assa nos materiais dela; e a emissão.
@see import-export

## Grafo de texturas {#texture-graph}
@tags grafo texturas procedural nodes designer gerador filtro misturar saida exportar png exr semente miniatura
O editor Grafo de texturas (grupo Nodes; Shift+F3 passa por ele) faz texturas procedurais com nodes, como num programa de autoria de materiais. Cada node dá uma imagem inteira e mostra a miniatura dela em cima; os nodes são os mesmos procedurais, geradores e filtros das camadas da Texturização, com os mesmos parâmetros, mais Cor uniforme, Misturar e Saída.
- Os grafos ficam na cena: o seletor do cabeçalho escolhe, Novo cria (uma cor uniforme ligada a uma Saída de cor base), Duplicar copia, o campo ao lado renomeia. Vão no arquivo .tlend e no desfazer.
- As ligações levam imagens: uma saída de imagem só liga numa entrada de imagem. Os parâmetros são campos do node. Filtros precisam de uma imagem ligada; os geradores usam mapas da malha neutros.
- Misturar põe o primeiro plano sobre o fundo por um modo (copiar, somar, subtrair, multiplicar, máximo, mínimo, tela, sobrepor), com a opacidade e a máscara (o primeiro canal dela).
- Saída: o uso (cor base, normal, rugosidade, metálico, altura, oclusão, emissão, opacidade, outro) dá o nome do arquivo, <grafo>_<uso>; um nome dado ao node (F2) vale no lugar do uso.
- Cabeçalho: tamanho dos mapas (256 a 4096), semente (somada à de cada node), formato (PNG 8 ou 16 bits, OpenEXR half ou float) e Exportar..., que pede a pasta e grava cada Saída. No EXR a cor base e a emissão saem linearizadas; os outros mapas saem como estão.
- Ctrl+Shift+clique num node mostra a imagem dele grande no canto do editor (de novo: some).
@see texture-layers texture-export

# Materiais {#shading}
Materiais com os nodes do Blender.

## Editor de shader {#shader-editor}
@tags nodes material principled bsdf shader ligacao busca recentes historico
O Editor de shader (espaço de trabalho Shading) edita a árvore de nodes do material ativo. Os 61 tipos de node do Blender estão disponíveis: Principled BSDF, Emission, Mix Shader, texturas, Color Ramp, Math, Mapping, volumes e outros.
- {key:NODE_ADD} abre o menu Adicionar com busca de nodes. Sem nada digitado, os 6 nodes usados por último ficam no topo; digitando, os recentes vêm primeiro entre os resultados.
- Arraste de um socket para outro para ligar. Soltar um fio no vazio abre a busca já filtrada e cria o node ligado. Sem nada digitado, o topo mostra 3 nodes recentes que aceitam o fio e 3 que se ligam melhor a ele (mesmo tipo primeiro, depois conversão).
- O histórico da busca fica no userpref.ini (seção [node_editor]).
- Arraste o fundo para selecionar por caixa; {key:NODE_DELETE} exclui, {key:NODE_DELETE_RECONNECT} exclui religando; {key:NODE_DUPLICATE} duplica; duplo clique no cabeçalho de um node renomeia.
- O cabeçalho tem os menus Exibir, Adicionar e Node (com o Node Wrangler), o tipo de shader (Objeto: o material do objeto ativo, também de hair, curvas e objetos Volume; Mundo: a árvore do mundo) e escolhe o slot e o material (Novo, Duplicar).
- Prévias acima dos nodes: painel lateral, aba Opções.
- Organizar (botão no cabeçalho de todo editor de nodes: Shader, Compositor, Simulação, Multidão, Geometry Nodes e Texture Graph; também em Node > Organizar e na seta ao lado do botão) arruma o gráfico inteiro de forma legível: cada node numa coluna pelas ligações (a saída à direita), menos cruzamentos, alinhados com os sockets que alimentam, sem sobrepor; grafos separados ficam um embaixo do outro e os nodes soltos numa fileira abaixo. {key:NODE_ARRANGE_ALL} organiza tudo, {key:NODE_ARRANGE_SELECTED} só os selecionados. Para os selecionados: {key:NODE_ALIGN_ROW} alinha em linha, {key:NODE_ALIGN_COLUMN} em coluna, {key:NODE_DISTRIBUTE_X} e {key:NODE_DISTRIBUTE_Y} distribuem com o mesmo espaço na horizontal e na vertical, {key:NODE_STACK} encosta uns nos outros. Cada um é um passo de desfazer.
@see material-library node-navigation node-previews color-ramp node-wrangler image-textures world world-volumes node-reference

## Criar materiais: biblioteca, camadas, parâmetros e instâncias {#material-library}
@tags biblioteca materiais predefinicoes miniaturas busca camadas mascara opacidade parametros instancias substance unreal soltar texturas dicas
O jeito rápido de fazer qualquer material, sem montar nodes à mão (tudo continua editável no Editor de shader):
- **Biblioteca de materiais** (botão Biblioteca do Editor de shader, Biblioteca... na aba Material, menu do slot): os materiais prontos com uma esfera renderizada, por grupos (Básicos, Metais, Vidros, Pele e orgânicos, Estilizados, Tecidos, Líquidos, Terreno, Natureza e construção, Hair, Efeitos) e uma busca que ignora acentos (metal, vidro, pele, toon...). Um clique põe o material no slot ativo; a janela fica aberta para experimentar outro.
- **Camadas** (aba Material > Superfície): o material é uma pilha de camadas, a de cima por cima das de baixo, como no Substance. "+ Camada" põe um shader novo; "Da biblioteca" põe um material pronto (ferrugem, verniz, neve...). Cada camada tem o shader e os campos dele, a máscara (Ruído, Manchas, Imagem, Virado para cima, Por altura, Pelo ângulo da vista, Atributo de cor), a opacidade, o limiar, a suavidade e o inverter da máscara, a escala; as setas sobem e descem, o X remove. Por baixo são nodes Misturar shader comuns (renderizam igual, vão para o .blend); qualquer árvore feita de Misturar shader aparece como camadas.
- **Parâmetros**: clique com o botão direito numa entrada (no node ou na aba Material) > Expor como parâmetro. Entra um node Valor/RGB com o nome da entrada, e o valor aparece na seção Parâmetros da aba Material: o painel simples de um material complexo.
- **Instâncias** (aba Material > Criar instância): um material novo que segue o material base. Mudar os nodes do base muda todas as instâncias; cada instância só muda os parâmetros marcados (a caixa ao lado de cada um). Tornar independente solta a instância. Variações de um mesmo look sem copiar a árvore, como as Material Instances do Unreal.
- **Soltar texturas**: arraste imagens do Explorer para o Editor de shader. Os nomes que dizem o que são (albedo, roughness, normal, height...) vão para o BSDF Principled como no Principled Texture Setup do Node Wrangler; uma imagem sem nome conhecido entra na Cor base.
- **Dicas**: parar o mouse sobre o cabeçalho de um node, uma entrada ou uma saída (ou um campo da aba Material) mostra a explicação do manual.
@see shader-editor node-wrangler node-reference image-textures

## Navegar no editor de nodes {#node-navigation}
@tags navegar zoom pan caneta toque touchpad trackpad pinca roda mouse enquadrar
Como na View2D do Blender:
| Ação | Entrada |
|---|---|
| Mover a vista | botão do meio arrastando, ou Shift+meio |
| Zoom | roda do mouse; Ctrl+meio arrastando (direita/cima aproxima) |
| Mover para os lados | Ctrl+roda, ou a roda horizontal |
| Mover para cima/baixo | Shift+roda |
| Touchpad | dois dedos movem a vista; pinça dá zoom |
| Tela de toque | um dedo é o mouse; dois dedos movem a vista; pinça dá zoom |
| Enquadrar tudo / seleção | {key:NODE_FRAME_ALL} / {key:NODE_FRAME_SELECTED} |
| Aproximar / afastar | {key:NODE_ZOOM_IN} / {key:NODE_ZOOM_OUT} |
- Valem as Preferências de navegação: Emular mouse de 3 botões (Alt+esquerdo faz o botão do meio: Alt+arrastar move, Ctrl+Alt+arrastar dá zoom — o jeito de navegar com caneta), Inverter direção do zoom, Zoom na posição do mouse (desligado, o zoom é no meio do editor, como no Blender) e Sensibilidade do zoom (no arraste).
- Caneta: tocar clica, arrastar arrasta, o botão lateral clica com o direito.
@see shader-editor preferences

## Rampa de cor {#color-ramp}
@tags color ramp rampa paradas gradiente arrastar inverter distribuir
O node Rampa de cor (Color Ramp), no node e na aba Material das Propriedades:
- Clique na faixa escolhe a parada mais perto (até 50 px); arrastar move a parada (passa das outras); Ctrl+clique adiciona uma parada naquele ponto, com a cor que a rampa tinha ali. Cada arraste é um passo de desfazer.
- + adiciona entre a parada ativa e a vizinha; − remove a ativa (fica ao menos uma); a seta abre Inverter rampa de cor, Distribuir paradas a partir da esquerda, Distribuir paradas igualmente e Restaurar rampa de cor.
- Abaixo da faixa: o índice e a posição da parada ativa, e a cor (com alfa; clique para o seletor).
- Interpolação: Linear, Suave, Constante, B-Spline e Cardinal (até 16 paradas).
@see shader-editor

## Node Wrangler {#node-wrangler}
@tags node wrangler ctrl t textura mapeamento principled juntar merge lazy connect preview previa trocar swap
Os operadores mais usados do add-on Node Wrangler do Blender, com os mesmos atalhos (menu: {key:NW_MENU}, ou Node > Node Wrangler):
- Ctrl+Shift+clique num node: pré-visualiza (liga a saída a um node Emissão "Emission Viewer" na Superfície da Saída do material; clicar de novo passa para a próxima saída; um shader vai direto e o visualizador some).
- {key:NW_TEXTURE_SETUP}: Imagem + Mapeamento + Coordenadas de textura na primeira entrada livre dos nodes selecionados (numa textura procedural, só Mapeamento com Gerado).
- {key:NW_PRINCIPLED_SETUP}: escolha várias imagens; pelos nomes dos arquivos (color/diffuse/albedo, rough/gloss, metal, normal (OpenGL), bump, disp/height, spec, emission, alpha, ao) elas vão para as entradas do BSDF Principled ativo, com Mapa normal, Relevo, Deslocamento na saída e um Mapeamento para todas.
- Alt+arrastar com o direito de um node a outro: liga pela saída e entrada mais prováveis; Shift+Alt: escolhendo os sockets; Ctrl+Shift: mistura os dois.
- {key:NW_MERGE_MIX}, {key:NW_MERGE_ADD}, {key:NW_MERGE_MULTIPLY}, {key:NW_MERGE_SUBTRACT}, {key:NW_MERGE_DIVIDE}: juntam os selecionados (cores com Misturar, valores com Matemática, shaders com Misturar/Somar shader). Com Ctrl+Alt sempre Misturar; com Ctrl+Shift sempre Matemática.
- {key:NW_SWAP_LINKS} troca as ligações; {key:NW_DETACH_OUTPUTS} separa as saídas; {key:NW_DELETE_UNUSED} exclui os nodes sem uso; {key:NW_LINK_ACTIVE} liga o ativo aos selecionados; Alt+setas mudam o fator da mistura; {key:NW_CLEAR_LABEL} limpa rótulos; {key:NW_RESET_NODES} restaura os valores.
@keymap NODE
@see shader-editor image-textures

## Texturas de imagem {#image-textures}
@tags imagem png jpeg textura image texture srgb lista seletor
O node Image Texture lê arquivos PNG e JPEG. O campo da imagem é o seletor do Blender: a seta mostra as imagens da cena (com busca) para pôr no node; o nome renomeia a imagem; os botões criam uma nova, abrem um arquivo ou desligam a imagem (X). Ajustes: interpolação Linear ou Closest; extensão Repeat, Extend, Clip ou Mirror; espaço de cor sRGB ou Não-cor (para mapas de normal e rugosidade); alfa associado. A imagem aparece na viewport com a cor Textura, no Editor de imagem e no fundo do Editor de UV.
@see image-editor texture-view shader-editor

## Mapas normais, relevo e deslocamento {#normal-maps}
@tags normal map mapa normal relevo bump deslocamento displacement tangente altura
- Mapa normal (Normal Map): ligue uma Image Texture em Não-cor na Cor e a saída na Normal do Principled BSDF. Espaço tangente (o padrão: segue a UV do objeto), do objeto, do mundo e os espaços "do Blender" (Y e Z invertidos). Força 0 mantém a normal da superfície, 1 é o mapa inteiro. Convenção DirectX (Blender 5.1+) inverte o verde.
- Relevo (Bump): a Altura vira uma normal; Distância escala o efeito; Largura do filtro (0,1 como no Blender 4.1+) é a distância, em pixels, das amostras da altura.
- Deslocamento: ligue um node Deslocamento (Altura, Nível médio, Escala) ou Deslocamento vetorial na entrada Deslocamento da Saída do material. Como o padrão do Blender ("Só relevo"), a superfície não se move: o deslocamento vira a normal de sombreamento de todo o material.
- Normal, Rotação vetorial e as Curvas (RGB, vetoriais e de valor) funcionam como no Blender. Chanfro e Oclusão de ambiente são aproximados (a normal de entrada; oclusão 1).
@see image-textures shader-editor blend-materials

## Materiais importados do Blender {#blend-materials}
@tags blend importar materiais texturas empacotadas grupos nodes pack unpack caminho imagem faltando
Ao importar um .blend (Arquivo > Importar > Importadores especiais > Blender) cada material vem com a árvore inteira, ligada como no Blender:
- Imagens empacotadas no .blend são gravadas na pasta <arquivo>_textures, ao lado do .blend (sem permissão de escrita: em %APPDATA%\Tlender\textures); importar de novo reaproveita os arquivos.
- Caminhos relativos (//) são resolvidos pela pasta do .blend. Uma imagem que não está no caminho gravado (modelos baixados guardam o caminho do autor) é procurada pelo nome ao lado do .blend e numa pasta textures; o relatório conta as achadas e as que faltam (essas aparecem em magenta, como no Blender).
- Grupos de nodes são expandidos dentro do material (aninhados também), com os valores de cada instância. Nodes mudos saem e as ligações passam por eles; reroutes e frames não viram nodes.
- Até 256 nodes por material: o que chega à Saída do material entra primeiro.
- O modo do alfa de cada imagem vem junto (Direto, Pré-multiplicado, Canais empacotados, Nenhum, no node Textura de imagem) e a cor sai como no Cycles: só imagens de cor com alfa Direto têm a cor multiplicada pelo alfa; Non-Color e Canais empacotados dão a cor do arquivo (máscaras guardadas em PNG com transparência).
- Atributo de cor e atributos que não são a UV dão zero (as malhas do Tlender ainda não têm atributos de cor), como um atributo ausente no Cycles.
@see import-export normal-maps image-textures

## Mundo {#world}
@tags mundo world fundo background hdri hdr exr ambiente environment textura de ambiente equiretangular bola espelhada amostragem mapa importancia luz ceu
A aba Mundo das Propriedades (o globo, depois da Cena) mostra o mundo da cena como no Blender: uma árvore de nodes cuja Saída do mundo dá a luz que vem de todas as direções (Superfície) e o meio que enche o espaço (Volume).
- Superfície: Fundo (cor e intensidade), Emissão, Misturar e Somar shader. Ligue texturas na cor: Textura de ambiente (uma imagem HDRI .hdr ou .exr em projeção equiretangular ou bola espelhada), Gradiente, Ruído, Coordenadas de textura (Gerado é a direção), Mapeamento (para girar o HDRI), Caminho de luz (uma cor para a câmera e outra para a luz) e as outras.
- Editar no Editor de shader (ou o seletor Objeto / Mundo no cabeçalho do Editor de shader) mostra a árvore inteira; o menu Adicionar oferece só os nodes do mundo.
- Configurações > Amostragem: Automática (padrão) ou Manual (Resolução do mapa) amostram o mundo como uma luz pelo seu mapa de importância, como o Cycles: um HDRI com sol fica sem ruído; Nenhuma só o vê pelos raios que saem da cena.
- Exibição na viewport > Cor: o fundo Mundo da vista Sólido.
- Imagens HDR: .hdr (Radiance) e OpenEXR (sem compressão, RLE, ZIP, ZIPS e PIZ) são lidas em ponto flutuante; o render guarda-as em RGBE (0,4% de precisão).
- Um arquivo antigo (só com a cor do mundo) abre com a árvore padrão: Fundo com a cor e a força de antes.
> Um mundo de uma cor só renderiza como antes, sem custo; um mundo de nodes usa o kernel com nodes.
@see world-volumes shader-editor viewport-shading render-settings

## Subsuperfície {#subsurface}
@tags subsuperficie subsurface sss pele cera marmore leite jade random walk skin burley bssrdf raio espalhamento translucido
A luz que entra no material, se espalha dentro dele e sai em outro ponto (pele, cera, mármore, leite, folhas): o random walk do Cycles 5.x, igual na CPU, na GPU e no Render X.
- No BSDF Principled: Subsurface Weight liga (0 = desligado, 1 = toda a parte difusa vira subsuperfície), Raio (a distância média por canal: vermelho maior que azul na pele), Escala (multiplica o raio: em metros na escala da cena), IOR (só no Random Walk (Skin)) e Anisotropia. A cor é a Cor base. Método (no node): Random Walk (o padrão do Blender: entra pela superfície rugosa e anda dentro da malha), Random Walk (Skin) (metade da luz entra direto, como a pele; o raio vale como no dipolo do Blender) e Christensen-Burley.
- O node Espalhamento subsuperficial (Adicionar > Shader) faz só a subsuperfície (saída BSSRDF), com Cor, Escala, Raio, IOR, Rugosidade, Anisotropia e Normal, para misturar com outros shaders.
- A malha precisa ser fechada e ter o tamanho certo: a luz anda dentro dela. Malhas finas deixam a luz passar (orelhas, folhas contra o sol); outras malhas dentro não bloqueiam o caminho.
- Custa só nas cenas que usam: o kernel da GPU tem uma variante com a subsuperfície, compilada na primeira vez que uma cena a pede.
- Na Prévia do material a subsuperfície aparece como a cor difusa (sem a luz atravessando); na aba Texturing o canal Scattering é o Subsurface Weight, e o painel do texture set tem o método, o raio, a escala, o IOR e a anisotropia do material.
@see shader-editor noise-texture texture-layers

## Textura de ruído {#noise-texture}
@tags ruido noise textura 4d w animar fbm multifractal hibrido cristas ridged terreno heterogeneo hetero musgrave detalhe rugosidade lacunaridade ganho distorcao
A Textura de ruído do Blender 4.1+: o ruído de Perlin em fractal, com as mesmas saídas do Cycles.
- Dimensões: 1D (só W), 2D (X e Y do vetor), 3D (o padrão) e 4D (o vetor e W). Em 4D, animar W muda o ruído sem ele andar no espaço (fumaça, água, fogo).
- Tipo: fBM (o padrão), Multifractal, Multifractal híbrido, Multifractal com cristas e Terreno heterogêneo (o antigo node Musgrave, que entra assim quando um .blend antigo o tem). Deslocamento só aparece nos três últimos, Ganho nos de cristas e híbrido.
- Detalhe (oitavas, também fracionárias), Rugosidade, Lacunaridade, Distorção e Normalizar (fBM em 0 a 1).
- Arquivos .tlend de antes (o ruído 3D fBM) abrem iguais.
@see shader-editor subsurface

## Prévias dos nodes {#node-previews}
@tags previa preview miniatura node esfera plano segundo plano
No painel lateral do Editor de shader ({key:NODE_SIDEBAR}), aba Opções: Mostrar prévias faz cada node mostrar uma miniatura da sua saída acima dele, como no Blender 4.x. O Tamanho (em pixels) e a forma dos shaders de superfície (Esfera ou Plano) ficam ali.
- Cada tipo de node mostra o que faz sentido: texturas (Textura de imagem, de ruído...), Rampa de cor, cores, valores, vetores e conversores aparecem como uma imagem plana nas coordenadas do plano; shaders de superfície (BSDF Principled, Difuso, Vidro, Misturar shader...) numa esfera iluminada por uma luz principal e uma de preenchimento; shaders de volume (Volume Principled, Absorção, Espalhamento, Fogo, Fumaça, Explosão, ou uma mistura deles) numa caixa com o volume dentro; e os nodes do Mundo num panorama de todas as direções.
- As prévias ficam atrás dos nodes (nunca escondem um node vizinho) e o Enquadrar tudo ({key:NODE_FRAME_ALL}) as inclui.
- As prévias são feitas em segundo plano na CPU (um círculo girando no canto enquanto isso) e guardadas pelo que entra no node: mudar um valor refaz só as prévias que ele alcança; mover ou renomear nodes não refaz nada.
@see shader-editor

## Mundo e volumes {#world-volumes}
@tags mundo world volume nevoa fumaca densidade previa do material
A Saída do mundo também tem Volume: um Volume Principled (ou Absorção, Dispersão) ligado nela enche a cena de névoa (aba Mundo).
Volumes em malhas: Principled Volume, Volume Scatter e Volume Absorption. Densidade constante é calculada de forma analítica; densidade com texturas usa ray marching (Passos máx. nas configurações de render).
Na Prévia do material, uma malha cujo material só tem Volume aparece como volume (o material é avaliado numa grade sobre a caixa do objeto, com texturas, e percorrido na vista, sobre as malhas e por trás delas); objetos Volume e domínios de fumaça também aparecem.
@see world render-settings

## Céu {#sky}
@tags ceu sky atmosfera nishita hillaire espalhamento rayleigh mie sol lua estrelas noite dia hora do dia latitude nuvens volumetricas vento cobertura amanhecer por do sol entardecer nublado tempestade predefinicao unreal
O céu físico do Tlender, como o Sky Atmosphere e as Volumetric Clouds da Unreal: a atmosfera da Terra (espalhamento de Rayleigh e Mie, ozônio) iluminada pelo sol e pela lua, as estrelas e uma camada de nuvens volumétricas, num node de Mundo. Funciona nos três motores (Ray Tracing, Render X e Tempo real) e na Prévia do material.
- Aba Mundo > Céu: as predefinições (Amanhecer, Manhã, Meio-dia, Tarde, Pôr do sol, Crepúsculo, Noite estrelada, Lua cheia, Parcialmente nublado, Nublado, Tempestade, Chuva e Ciclo de dia e noite) montam a árvore Céu > Fundo > Saída do mundo. Também em Adicionar > Simulação > Céu.
- Node Céu: Espalhamento Único (o modelo Nishita do Blender) ou Múltiplo (a luz que espalha várias vezes: horizonte e crepúsculo mais claros). Posição do sol: Manual (elevação e rotação), Hora do dia (hora, dia do ano, latitude e a direção do norte; Velocidade do tempo em horas por segundo anima o dia durante a reprodução) ou Objeto (o céu segue uma luz Sol: gire a luz para mover o sol).
- Sol: disco com escurecimento nas bordas, tamanho e intensidade. Com Posição do sol: Objeto, a luz Sol recebe a cor da atmosfera (laranja perto do horizonte, apagada à noite) e o disco só aparece para a câmera (sem sol dobrado). Criar sol que segue o céu faz essa luz.
- Lua e noite: a lua é uma esfera iluminada pelo sol, então a fase vem da posição (Fase da lua 0 nova, 0,5 cheia); ela ilumina o céu da noite. Estrelas (brilho e densidade) aparecem quando o sol desce; Brilho da noite controla a lua, as estrelas e o brilho do céu noturno.
- Nuvens: uma camada volumétrica (ruídos de Perlin e Worley, como os motores de jogos) com Cobertura, Densidade, Altitude, Espessura, Escala, Detalhe, Brancura (nuvens de tempestade são escuras) e o vento (direção e velocidade): elas andam com a timeline. Iluminadas pelo sol e pela lua com espalhamento múltiplo; as distantes somem na névoa do horizonte; escondem o sol, a lua e as estrelas atrás delas. Qualidade: Baixa a Ultra (a resolução do céu e os passos do raymarch).
- Textura de céu: o node do Blender (Espalhamento único / múltiplo; Preetham e Hosek / Wilkie viram o múltiplo), com os mesmos parâmetros e o mesmo brilho do Cycles; abre de arquivos .blend.
> O céu é calculado uma vez numa imagem (alguns milissegundos sem nuvens, ~0,1 a 1 s com nuvens) e refeito só quando algo muda: o sol, a hora ou as nuvens com vento. O disco do sol, a lua e as estrelas são desenhados na hora (nítidos em qualquer zoom).
@see world rain storm render-settings

## Tempestade e raios {#storm}
@tags tempestade cumulonimbo bigorna nuvem prateleira mammatus cortinas de chuva virga raio relampago trovoada clarao vento rajada cisalhamento clima predefinicao noite
O clima do Mundo: vento com rajadas e cisalhamento, nuvens de tempestade de verdade e raios que iluminam o céu e a cena. Funciona com o node Céu nos três motores (Ray Tracing CPU e GPU, Render X e Tempo real) e na viewport renderizada.
- Aba Mundo > Predefinições do céu e do clima: em Clima, Céu limpo, Parcialmente nublado, Nublado, Chuva, Tempestade, Tempestade de dia, Tempestade à noite, Tempestade ao pôr do sol, Supercélula ao longe e Linha de tempestade. As tempestades próximas ligam também a Chuva.
- Vento: a direção e a velocidade do node Céu movem as nuvens e as tempestades; Rajadas e Intervalo das rajadas variam o vento perto do chão; Cisalhamento (quanto mais forte o vento é a 10 km) e Giro com a altura fazem as camadas altas andarem diferente, inclinam as torres e espalham as bigornas.
- Tempestade (liga no cabeçalho): células de cumulonimbo na Distância e Direção escolhidas (uma ou uma linha de células), com base reta e escura, torre com bordas definidas (Definição), Topo na tropopausa, Intensidade e Escuridão da base. Bigorna (alcance, espessura, topo saliente), Nuvem prateleira na frente de rajada, Mammatus sob a bigorna e Cortinas de chuva sob a base (densidade, largura, Virga: a chuva que evapora antes do chão). As células andam com o vento (Movimento).
- Raios da tempestade (liga no cabeçalho): aleatórios pela Frequência e Semente em volta das células, ou marcados à mão num quadro (Raio no quadro atual: direção, distância, intensidade, tipo). Nuvem-solo: o canal ramificado desce como líder escalonado e pisca com os Retornos; Dentro da nuvem: só o clarão iluminando a nuvem por dentro. Intensidade, Cor, Ramificação, Duração, Largura do canal, Brilho nas nuvens e Tamanho do clarão.
- Iluminar a cena: as luzes Raio.1 a Raio.4 acompanham os raios e iluminam os objetos de verdade; a direção do raio dá a das sombras. Brilho na cena: a irradiância no pico, como a força de um sol.
> As nuvens de tempestade são assadas com o céu (como as outras nuvens); os raios são desenhados pelo kernel no tempo da cena, então dar play não refaz o céu. Na viewport os raios de cada intervalo de 20 s entram de uma vez. A chuva e outros sistemas leem o vento, as rajadas e a intensidade da tempestade pela API do clima.
@see sky rain world

## Chuva {#rain}
@tags chuva rain molhado wet poca puddle respingo splash goteira gota escorrer agua telhado brasilit fibrocimento clima weather tempestade easy rain unreal ondulacao
A chuva do Tlender, como o Easy Rain da Unreal: gotas caindo em volta da câmera que batem nas superfícies e respingam, o chão que molha onde a chuva alcança (embaixo de um telhado continua seco), poças onde a água realmente junta, água escorrendo nas rampas e pingando das beiradas (as goteiras de um telhado ondulado de fibrocimento), ondulações nas poças. Em tempo real em todas as vistas e no render final.
- Aba Mundo > Chuva: ligue no cabeçalho do painel. Predefinições: Garoa, Chuva fraca, Chuva moderada, Chuva forte e Tempestade de chuva (cada uma põe também um céu de chuva). Também em Adicionar > Simulação > Clima.
- Gotas: Intensidade (mm/h), Tamanho das gotas (as maiores caem mais rápido), vento (direção e velocidade: inclina a chuva e molha as paredes do lado do vento), Raio das gotas em volta da câmera, Brilho, Comprimento dos rastros, Respingos e Goteiras.
- Superfícies: Molhar todos os materiais (todo material escurece, brilha e ganha poças e ondulações) ou só os que usam os nodes da chuva; Molhado e Tempo para molhar, Poças e Tempo para encher (contados a partir do Quadro inicial), Profundidade das poças e Escala do relevo (onde as poças se formam em chão plano), Água escorrendo e Ondulações.
- Mapa: a chuva "vê" a cena de cima, na direção em que cai, num mapa de alturas sobre a Área (0: as malhas visíveis); dele saem as poças (as depressões cheias), o fluxo da água e as goteiras (onde muita água sai de uma beirada). Refeito quando a cena muda; Mapa estático só ao pedir (Refazer o mapa).
- Nodes: Informações da chuva (Molhado, Poça, Fluxo de água, Escorrimento, Exposto à chuva, Normal com as ondulações), Superfície molhada (uma cor, rugosidade e normal secas viram molhadas, com o revestimento de água: ligue no BSDF Principled; o Molhado extra lê o atributo "wetness" das malhas) e Ondulações da chuva (a textura dos anéis).
- Materiais: Predefinição > Asfalto na chuva, Telhado de fibrocimento, Concreto na chuva e Piso de pedra na chuva, Vidro com gotas de chuva e Parede com gotas de chuva.
- Com tudo se movendo: mover objetos, animar e dar play com a chuva ligada não trava. O mapa é atualizado só em volta do que mudou (alguns milissegundos); uma mudança grande (a Área, o vento, a rua inteira) é refeita em segundo plano enquanto o mapa de antes continua valendo. No Tempo real e na viewport renderizada a chuva é atualizada a cada quadro sem converter a cena.
- Molhar e secar com o tempo: durante a reprodução, o que entra na chuva molha aos poucos (Tempo para molhar) e o que ela deixa de alcançar (um telhado que passa por cima) seca em Tempo para secar; respingos das gotas deixam pontos molhados que somem. Editar sem a reprodução mostra a cena como se sempre estivesse assim.
- Gotas nas paredes e janelas: com Molhar todos os materiais, os vidros e paredes que a chuva alcança ganham gotas que ficam e gotas que escorrem pelo mundo deixando rastro (o vidro é visto através delas). O node Gotas escorrendo faz o mesmo em qualquer material, sem a chuva.
- Objetos que se movem (Molhado próprio): um personagem com armature ou algo animado leva o próprio molhado: molha onde a chuva o alcança (mais rápido numa chuva densa e se for poroso), sai de baixo da chuva molhado e pingando e seca aos poucos (Secagem do objeto, ou o Tempo para secar da chuva; mais devagar se poroso, mais rápido quando se move). As gotas nele grudam, crescem e escorrem com a gravidade e com a aceleração dele (quem começa a correr deixa as gotas para trás, quem para joga para a frente), deixando rastro; as que soltam caem. Tudo segue a malha deformada no mesmo quadro e é simulado quadro a quadro: pular na timeline simula os quadros do meio, voltar mostra o que já foi feito. Cada objeto escolhe (painel Chuva, objeto ativo): Automático, Molhado próprio, Pelo mapa ou Nunca molha, e a Porosidade.
- Respingos pela superfície: as coroas tomam a forma do chão e do ângulo da gota: redondas onde ela cai reta, esticadas e jogadas para a frente numa rampa ou parede batida inclinada, maiores na água (Tamanho dos respingos).
- Campos de força: com Campos de força ligado, a chuva e a neve seguem os campos da cena (vento, turbulência, vórtice...), integrados ao longo da queda.
- Neve (Tipo: Neve, ou as predefinições Neve fraca, Neve, Nevasca): flocos que caem a ~1 m/s oscilando (Oscilação), levados pelo vento; a neve junta nas superfícies que ela alcança viradas para cima (Acúmulo, Tempo para cobrir, Ângulo máximo, Altura mínima), com Nevar em todos os materiais ou pelo node Shader com neve. Nos objetos que se movem ela junta nas partes de cima e cai com um tranco.
- Nodes Shader molhado e Shader com neve: encaixe no fim da cadeia de shaders (entra o Shader, sai molhado ou com neve, com uma saída Máscara); sem a chuva, o Fator faz o efeito (Prévia do material).
> Para as goteiras de um telhado ondulado, modele a ondulação na malha: a água corre pelos vales e pinga nas pontas deles.
@see sky world

## Materiais de simulação {#sim-materials}
@tags agua oceano lago onda espuma tecido algodao denim seda veludo la trama terra solo lama poca areia grao cintilacao neve gelo rocha casca arvore folha nervura lava rachadura molhado umidade tijolo pedra calcada fibra magica atributo simulacao
Nodes para os materiais das simulações e da natureza ({key:NODE_ADD} > Shader, Textura e Cor). Os shaders são feitos dos BSDFs que já existem (Principled, Vidro, Brilhante, Translúcido, Emissão) com a própria textura e o próprio relevo: entradas simples, bons padrões, a mesma imagem na CPU e na GPU, e nenhum custo no render de quem não os usa.
| Shader | O que faz |
|---|---|
| Água | Vidro com o IOR da água (1,333), ondas de oceano e marolas no relevo (Escala, Altura, Direção, Tempo para animar), espuma nas cristas (Quantidade) ou por uma máscara (ligue um atributo de espuma). A saída Volume absorve pela profundidade; sem ela, o próprio vidro tinge o que se vê através dele. |
| Água estilizada | Faixas de cor da rasa à funda pelo ângulo da vista, espuma em células que andam com o Tempo, um brilho de Fresnel. |
| Tecido | Algodão, Jeans, Seda, Veludo ou Lã: a trama (tafetá, sarja, cetim, cesta) colore os fios e dá o relevo, a penugem é o aveludado do Principled, a seda é anisotrópica, a Translucidez deixa a luz passar. |
| Terra | Duas cores, pedrinhas espalhadas e Umidade. |
| Lama | Molhada (mais escura e brilhante), poças lisas onde está mais molhada e rachaduras de placas secas conforme seca. |
| Areia | Grãos de cores variadas, ondulações do vento, cintilação (grãos que viram espelhos) e Umidade. |
| Neve | Subsuperfície, relevo suave e cintilação. |
| Gelo | Transmissão clara, manchas de geada e rachaduras finas. |
| Rocha | Duas cores, estratos e rachaduras. |
| Casca de árvore | Fibras e rachaduras ao longo do eixo do tronco. |
| Folha | Nervuras pelo mapa UV, translúcida dos dois lados. |
| Lava | Crosta escura sobre rachaduras incandescentes (corpo negro pela Temperatura); o Calor espalha o brilho e o Fluxo anima. É uma luz do render. |
- Texturas: Tijolos e Mágica (as do Blender, iguais ao Cycles), Trama, Rachaduras, Pedras, Grãos (com a Faceta para cintilação), Oceano (ondas de crista aguda; Repetível dá a volta a cada 1 / Escala) e Fibras.
- Molhado (Cor): escurece, alisa e cobre de água qualquer cor: ligue Cor, Rugosidade e Revestimento num Principled.
- Atributos das simulações: o node Atributo lê pelo nome um atributo da malha (umidade, espuma, velocidade, idade... gravados pelas simulações) ou um grupo de vértices; o Atributo de cor lê um atributo de cor (vazio: o primeiro). Ligue o resultado na Umidade, na Máscara da espuma etc.
- Predefinições: Material > Predefinição... (grupos Líquidos, Tecidos, Terreno, Natureza e construção).
- .blend: Tijolos e Mágica entram e saem; os outros são do Tlender (ficam de fora da exportação, como o Hair Toon).
@see shader-editor hair-shading world-volumes

## Referência de nodes {#node-reference}
@tags nodes referencia lista todos explicacao exemplo shader mundo compositor animgraph entradas saidas
Todos os nodes de todos os editores de nodes do Tlender (Shader, Mundo, Compositor e AnimGraph), desenhados como no editor e agrupados por categoria. Clique num node para abrir a explicação: o que ele faz, cada entrada, saída e propriedade (com o valor padrão), dicas e um exemplo de uso desenhado. Nos shaders e texturas aparece a prévia renderizada do node e do resultado do exemplo.
- As abas escolhem o editor; o campo Filtrar nodes procura pelo nome, pelo nome do Blender (idname) e pelas palavras da explicação.
- A pesquisa do manual também acha nodes: eles aparecem abaixo dos tópicos.
- {key:HELP} com o mouse sobre um node no Editor de shader, no Compositor ou no AnimGraph abre a explicação dele aqui.
- Clique de novo num node aberto para fechá-lo; Recolher todos fecha todos.
> A lista vem das tabelas de nodes do programa: um node novo aparece sozinho (o texto dele fica em docs/nodes_pt.md, nodes_en.md e nodes_es.md).
@see shader-editor compositor-nodes animgraph-editor sim-materials world

# Iluminação {#lighting}
Ferramentas para quem ilumina cenas: a aba Lighting, o Editor de luzes, posicionar pela superfície, linking, grupos de luzes com remix ao vivo, IES, gobos, portais e rigs prontos.

## A aba Lighting {#lighting-tab}
@tags lighting iluminação aba luzes viewport renderizada exposição cor falsa heatmap
A aba Lighting abre uma vista 3D grande já no sombreamento Renderizado, o Editor de luzes embaixo e o Outliner e as Propriedades à direita.
- A barra de ferramentas da vista tem Posicionar realce, Posicionar pela normal, Mirar e Orbitar luz (veja Posicionar luzes), Luz da vista, Mirar seleção e Cor falsa.
- Cor falsa troca a transformação de vista para a Cor falsa da gestão de cor (uma escala de exposição) e mostra a legenda; aperte de novo para voltar.
- O painel lateral (N) tem a aba Iluminação com a luz ativa: tipo, potência na unidade escolhida, temperatura, exposição, grupo e linking.
- A viewport renderizada mostra a contribuição de cada luz: com Solo ligado em alguma luz, só as em solo iluminam.
@see light-editor light-placement rendered-viewport color-management

## Editor de luzes {#light-editor}
@tags editor de luzes tabela light editor mixer lote batch solo temperatura kelvin lumens lux ev candela unidade
O Editor de luzes é uma tabela com todas as luzes da cena (também como editor em qualquer área: Editor de luzes, no grupo Dados).
- Colunas: ligada, solo, nome, tipo, cor, temperatura em K, intensidade, exposição, tamanho e grupo.
- A intensidade aparece na unidade escolhida no cabeçalho: watts, lúmens (683 lm/W), candelas ou EV. O valor é sempre guardado em watts, como no Blender.
- Selecionar várias linhas (Ctrl e Shift) e mudar um campo muda todas as selecionadas de uma vez.
- O filtro procura pelo nome; o botão + adiciona luzes, predefinições e rigs.
- A aba Grupos e mixer lista os grupos de luzes com ganho (exposição), tom, mudo e solo; a aba Linking mostra quem cada luz ilumina e quem faz sombra.
@see light-groups light-linking lighting-tab

## Posicionar luzes {#light-placement}
@tags realce highlight difuso diffuse mirar aim orbitar orbit superfície reflexo posicionar colocar luz
As ferramentas de posicionamento movem a luz ativa clicando na superfície do objeto:
- Posicionar realce: a luz vai para onde o reflexo especular aparece no ponto clicado, vista da câmera (o reflexo da vista pela normal).
- Posicionar pela normal: a luz vai para fora ao longo da normal do ponto, na mesma distância, e aponta para ele.
- Mirar: a luz fica onde está e passa a apontar para o ponto clicado (o alvo fica guardado).
- Orbitar luz: arrastar gira a luz em volta do alvo, mantendo a distância.
Arrastar mostra a prévia; soltar confirma num passo de desfazer, clique direito ou Esc cancela. Mirar seleção aponta as luzes selecionadas para o objeto ativo (ou o cursor 3D); Luz da vista põe a luz ativa no lugar da vista, olhando para onde ela olha.
@see lighting-tab transform

## Temperatura, unidades e espalhamento {#light-temperature}
@tags temperatura kelvin corpo negro blackbody exposição normalizar spread espalhamento área sombra
- Temperatura: com Usar temperatura, a cor da luz vem do corpo negro na temperatura em K (a curva do Blender, com luminância 1) multiplicada pela cor.
- Exposição: multiplica a potência por 2^exposição.
- Normalizar (área, pontual com raio, sol): desligado, a potência não é dividida pelo tamanho da luz (o Normalize do Blender 4.2+).
- Espalhamento (luz de área): estreita o cone de emissão como uma colmeia de softbox. A amostragem só sorteia a parte da luz que alcança o ponto, como o Cycles.
- Projetar sombras: desligado, a luz ilumina através de tudo.
@see lights light-editor

## Light linking e shadow linking {#light-linking}
@tags light linking shadow linking receptores bloqueadores incluir excluir coleção sombra
Como no Cycles 4.0+, cada luz (ou malha emissiva) pode escolher o que ilumina e o que faz sombra dela:
- Receptores: uma coleção. Incluir = a luz só ilumina os objetos dela; Excluir = ilumina todos menos eles.
- Bloqueadores: uma coleção. Incluir = só os objetos dela fazem sombra dessa luz; Excluir = todos menos eles.
- Na aba Objeto da luz (Iluminação) ou no Editor de luzes > Linking; Iluminar só a seleção e Sombras só da seleção criam uma coleção com os objetos selecionados e a usam.
O kernel guarda até 32 combinações diferentes de linking na cena; a CPU e a GPU dão a mesma imagem.
@see light-editor collections

## Grupos de luzes e remix {#light-groups}
@tags grupos de luzes light groups aov passes remix mixer ganho tom ao vivo contribuição canal
Os grupos de luzes (os Light Groups do Cycles) separam a imagem em canais, um por grupo (ou um por luz), para remixar depois sem renderizar de novo:
- Crie os grupos no Editor de luzes > Grupos e mixer e escolha o grupo de cada luz (e do mundo).
- Modo do mixer: Desligado, Um canal por grupo ou Um canal por luz (até 16 canais).
- Ganho em EV, tom, mudo e solo de cada canal mudam a imagem na hora, na viewport renderizada e na janela do render (F12), sem recomeçar as amostras.
- Ao vivo (na aba Lighting): na viewport renderizada cada luz vira um canal, então mudar a cor, a potência, a temperatura ou ligar e desligar uma luz também só remixa.
A soma dos canais mais o resto (o que não está em nenhum grupo) é a imagem original. A sessão de compositor usa os mesmos canais.
@see light-editor rendered-viewport render-output

## IES, gobos e portais {#light-ies}
@tags ies perfil fotométrico gobo cookie máscara janela persiana folhas portal mundo céu
- Perfil IES: escolha um arquivo .ies (LM-63) na luz pontual, holofote ou área. A intensidade segue o perfil (interpolação bicúbica, como o Cycles); Normalizar IES divide pelo máximo.
- Gobo: uma imagem que recorta a luz (holofote, área e sol). Há padrões prontos (janela, persiana, folhas, pontos, anel, softbox, listras) ou qualquer imagem; escala e rotação.
- Portal: uma luz de área marcada como portal não emite: ela guia as amostras da luz do mundo por uma janela ou porta, para interiores com menos ruído.
@see lights world-volumes

## Predefinições e rigs {#light-rigs}
@tags rig três pontos rembrandt borboleta split loop produto retrato exterior softbox stripbox octabox anel fresnel janela prática sol
Adicionar > Luz (e o botão + da aba Lighting) tem:
- Predefinições: Softbox, Stripbox, Octabox, Anel, Fresnel, Janela, Luz prática, Sol dourado, Sol do meio-dia e Portal do céu.
- Rigs de estúdio, montados em volta dos objetos selecionados (ou do cursor) e virados para a vista: Três pontos, Rembrandt, Borboleta, Split, Loop, Produto, Retrato e Exterior. Cada rig vira uma coleção, e as luzes de cada papel (principal, preenchimento, recorte...) entram num grupo de luzes próprio.
@see light-groups add-objects

# Render {#render}
Renderizar imagens e animações.

## Motores de render {#render-engines}
@tags ray tracing render x cycles redshift motor gpu cpu
Render > Motor de render (aba Render):
- Ray Tracing: path tracing sem viés, com as convenções do Cycles. A referência de qualidade.
- Render X: inspirado no Redshift. Usa um cache de irradiância para a luz indireta, amostragem adaptativa e filtro Gauss: bem mais rápido em interiores, com um pequeno viés.
- Tempo real: inspirado na Unreal Engine 5. Renderiza em milissegundos na GPU (luz indireta por cache de radiância, denoiser e TSR): para a viewport e renders rápidos.
Ray Tracing e Render X rodam na GPU (com ray tracing por hardware) ou na CPU e dão a mesma imagem nos dois.
> Na primeira vez que um tipo de material é renderizado na GPU, o kernel é compilado (aparece "Compilando o kernel da GPU"). Isso acontece em segundo plano e fica guardado: da próxima vez é imediato.
@see render-settings render-x realtime

## Configurações de render {#render-settings}
@tags amostras resolucao denoiser exposicao filmic saltos
Na aba Render:
- Dispositivo (GPU ou CPU), Amostras e Amostras viewport.
- Caminhos de luz: número de saltos.
- Denoiser (Open Image Denoise): remove o ruído no fim do render.
- Gestão de cor: transformação de vista (AgX, Filmic...), look, exposição e gama (dá para ajustar com a imagem pronta).
- Resolução X, Y e a porcentagem (100% como no Blender).
- Filme: o filtro de pixel do Cycles (Blackman-Harris de 1,5 px, Gaussiano ou Caixa) e a largura; vale para o Ray Tracing e o Render X.
- Pré-filtro do denoiser: Preciso (o padrão do Blender: limpa as guias de albedo e normal antes e mantém o detalhe das texturas), Rápido ou Nenhum.
- Janela de render: a roda dá zoom, o botão do meio move, Home ajusta e Numpad 1 mostra em 1:1 (pixels nítidos).
@see color-management render-output render-x

## Render X {#render-x}
@tags cache irradiancia adaptativo ruido limiar
Ajustes do Render X:
- Amostras mín. e Limiar de ruído: cada pixel para de amostrar quando o ruído fica abaixo do limiar (0 desliga).
- Cache de irradiância: Raio do cache (tamanho das células na tela) e Passes do cache (mais passes, mais células prontas e render mais rápido).
O cache fica desligado em cenas com volumes.
@see render-engines

## Tempo real {#realtime}
@tags tempo real realtime unreal lumen nanite tsr bloom exposicao viewport rapido jogo megalights restir texturas virtuais animacao luzes ghosting rastro
O motor Tempo real renderiza a cena inteira em poucos milissegundos na GPU (precisa de ray tracing por hardware), inspirado na Unreal Engine 5. É o motor para a viewport renderizada e para renders rápidos de animação.
- Visibilidade: os triângulos são agrupados em clusters, e a GPU descarta os que estão fora da tela ou escondidos atrás de outros (Hi-Z), sem nada na CPU.
- Materiais: todos os materiais de nodes da cena num só shader, compilado uma vez e guardado. Nada é pré-calculado por cena: abrir um arquivo ou mudar um material aparece no quadro seguinte.
- Luz direta de todas as luzes com sombras por raios; luz indireta (iluminação global) por um caminho por pixel e um cache de radiância no espaço do mundo, como o Lumen; reflexos nítidos e vidro seguem o caminho.
- Denoiser temporal e espacial, TSR (resolução interna menor reconstruída na da tela, com antialiasing), bloom e exposição automática; a gestão de cor (AgX, looks) é a da cena.
Ajustes (aba Render, com o motor Tempo real):
- Iluminação global, Sombras por ray tracing, Denoiser em tempo real.
- Resolução da viewport: 0 = automática (mantém ~60 FPS); 50–100% fixa a resolução interna.
- Quadros do render final: quantos quadros o F12 e cada quadro do Ctrl+F12 acumulam (mais: menos ruído).
- Tempo do render final (1 s): o F12 e cada quadro do Ctrl+F12 param de acumular neste tempo (pelo menos 8 quadros, a luz indireta por blocos de 2x2 e, se preciso, uma resolução interna menor que o TSR reconstrói); 0 = todos os quadros.
- Saltos especulares e Rugosidade dos reflexos: até onde o caminho segue por vidros e espelhos antes de usar o cache.
- Bloom, Exposição automática e a velocidade dela.
- Traços por tela: enquanto a vista muda, o primeiro salto da luz indireta lê a imagem do quadro anterior (resposta na hora); parada, o cache assume.
- MegaLights (Automático: a partir de 9 luzes; Desligado; Sempre) e Candidatas: cada pixel sorteia luzes, reaproveita as do quadro anterior e dos vizinhos (ReSTIR) e traça uma sombra só, então dezenas de luzes custam quase o mesmo que poucas.
- Texturas virtuais e o Pool: imagens a partir de 1 megapixel ficam na RAM e só os blocos de 128 x 128 que a câmera vê vão para a GPU, num pool de tamanho fixo; um bloco que ainda não chegou aparece numa versão reduzida.
Cena que se move: mover objetos, tocar a animação (personagens com armature e shape keys deformam na GPU, malhas editadas e simuladas pela CPU), mover e mudar luzes, adicionar, apagar e esconder objetos atualizam só o que mudou, no quadro seguinte, sem converter a cena de novo. Os vetores de movimento de cada objeto e o histórico mais curto do que se move deixam menos rastro. Mudar materiais, partículas, hair, volumes ou os ajustes do render converte a cena de novo (segundos numa cena pesada).
> Na primeira vez, o shader com nodes compila em segundo plano (até 2 minutos); enquanto isso a viewport mostra os materiais simplificados. Depois fica guardado.
> Volumes, névoa volumétrica, luzes volumétricas, profundidade de campo e desfoque de movimento: veja Névoa volumétrica e luzes volumétricas.
@see render-engines rendered-viewport render-output

## Desfoque de movimento {#motion-blur}
@tags motion blur desfoque movimento obturador shutter rolling vetor vector passos borrado
Render > Desfoque de movimento (aba Render), como o Motion Blur do Blender com as opções do Cycles:
- Posição: o obturador abre no quadro (Início), em volta dele (Centralizado, o padrão) ou fecha nele (Fim).
- Obturador: quantos quadros ele fica aberto (0,5 = meio quadro).
- Passos de movimento: posições avaliadas ao longo do obturador (1 = 3 posições, 2 = 5, 3 = 7). Mais passos seguem curvas e deformações rápidas.
- Curva do obturador: como ele abre e fecha (arraste os pontos ou use as predefinições Suave, Esfera, Raiz, Agudo, Linear, Máximo).
- Rolling shutter: as linhas da imagem são lidas de cima para baixo, como em câmeras de celular; Duração mistura isso com o desfoque comum.
- Leitura do sensor (sem o Desfoque de movimento): o rolling shutter da filmagem, sem borrar. É o tempo que o sensor leva para ler a imagem, em quadros, e o Sentido da leitura (de cima para baixo no celular deitado; pelas colunas no celular em pé). Cada linha do render vê a cena no instante em que foi lida, e o 3D encaixa na filmagem linha a linha. Importar RealScan e Montar cena do tracking preenchem os dois com os valores da tomada.
Borram: a câmera, a transformação dos objetos (inclusive giros: um objeto que gira mantém a forma) e as deformações da pose (armature, shape keys). Simulações não são avaliadas entre os quadros: os líquidos usam a velocidade da superfície; outros objetos simulados ficam nítidos.
- Simulações e instâncias (desligada por padrão): borra também o que uma simulação ou um instanciador move. Hair numa superfície que se mexe (os fios são refeitos em cada posição do obturador); partículas, tanto as esferas quanto os objetos instanciados, pela velocidade de cada uma; instâncias de coleção, que acompanham o Empty e o objeto; a espuma dos líquidos fica onde está. Nos volumes, o gás é lido de onde estava: precisa de uma grade de velocidade, que a fumaça e o fogo do Tlender dão no quadro que acabou de ser simulado (um quadro lido do cache ou de um bake sai sem desfoque) e que os arquivos VDB trazem como "velocity". No Tempo real vale para o render final (F12): a cena é convertida de novo no instante de cada quadro acumulado, o que deixa o F12 mais lento.
Funciona no Ray Tracing e no Render X, na GPU e na CPU, na renderização final e na viewport renderizada; no Tempo real, veja Névoa volumétrica e luzes volumétricas.
> Passe Vector: o movimento de cada pixel, em pixels por quadro (para o Vector Blur do compositor). Como no Cycles, só com o desfoque de movimento desligado.
@see render-settings render-output

## Névoa volumétrica e luzes volumétricas {#volumetrics}
@tags nevoa volumetrica fog neblina volumetric light feixe god rays raios luz visivel cinema 4d unreal froxels volumes fumaca fogo tempo real dof profundidade desfoque
A névoa volumétrica (aba Mundo > Névoa volumétrica) é um meio que enche a cena, como a Exponential Height Fog com Volumetric Fog da Unreal: espalha a luz das lâmpadas (com sombras: os feixes entre as frestas) e do mundo, e escurece o que está longe. Funciona no Ray Tracing, no Render X e no Tempo real.
- Densidade: a extinção por metro na altura base; Altura e Queda com a altura: a névoa afina subindo (0: a mesma em toda altura).
- Cor (albedo), Anisotropia (positiva: halos em volta das luzes) e Emissão.
- Início e Distância: sem névoa mais perto que o Início nem mais longe que a Distância, contados a partir da câmera.
- Ruído, Escala do ruído e Vento: fiapos que andam com o vento.
Luz volumétrica (propriedades da luz, como as luzes visíveis do Cinema 4D):
- Na névoa: quanto da luz desta lâmpada a névoa espalha (0 tira a lâmpada da névoa).
- Volume próprio: um feixe visível só desta luz, sem precisar de névoa: uma esfera do Alcance; num holofote, dentro do cone; numa luz de área, na frente dela. Intensidade, Suavidade da borda, Anisotropia, Ruído e Sombras volumétricas (os objetos cortam o feixe). Ele soma luz e não escurece o que está atrás.
Nos path tracers a névoa é um meio de verdade (amostrado sem ray marching) e respeita os Saltos de volume; os volumes próprios das luzes usam uma amostra equiangular e uma sombra por raio da câmera e de espelhos.
No Tempo real (Render > Volumes, névoa, DOF e motion blur):
- Névoa por froxels (células alinhadas com a vista e reprojetadas no tempo, como as da Unreal): Froxels (4, 8 ou 16 px), Fatias e Alcance da névoa (além dele, a névoa sem sombras).
- Volumes: objetos Volume, VDB, fumaça e fogo da simulação e malhas com Principled Volume, por ray marching com sombra própria e a luz do mundo. Amostras e Resolução. Até 8 volumes (os mais perto da câmera); cada um é iluminado pelas 3 luzes mais fortes.
- Profundidade de campo: a da câmera; na viewport por gather com tiles de círculo de confusão, no render final por amostras da lente (como os path tracers).
- Desfoque de movimento: o da cena (Render > Desfoque de movimento); na viewport enquanto a animação toca, por tiles de velocidade; no render final, a cena avaliada no tempo de cada quadro acumulado (como os path tracers).
> Na primeira vez o shader dos volumes com nodes compila em segundo plano; enquanto isso os volumes usam os valores constantes dos materiais.
@see world realtime motion-blur camera-dof smoke volume-objects

## Viewport renderizada {#rendered-viewport}
@tags renderizado viewport progressivo preview
No sombreamento Renderizado, a vista mostra o render de verdade. Cada mudança começa com pixels grandes e refina até a resolução cheia; a imagem anterior fica na tela até a nova ter uma amostra, então nada pisca ao navegar. Mexer só na câmera reaproveita a cena.
- Luzes (potência, cor, tamanho, lugar, temperatura, linking), valores de materiais (cores, rugosidade, escala de uma textura), a cor do mundo, os saltos e o filtro de pixel só regravam os dados do render na GPU: nada é convertido de novo, mesmo numa cena pesada. Mover uma lâmpada, o sol, uma câmera ou um empty também.
- Uma mudança que pede a cena de novo (malhas, objetos com geometria, uma ligação nova num material, o motor) é refeita na hora numa cena leve; numa cena pesada, enquanto um slider ou uma transformação são arrastados, a imagem acompanha de tempos em tempos e de novo ao soltar, e a interface não trava. Quando refazer leva tempo, aparece a barra de carregamento.
- Mudar o tamanho de uma área (arrastar a borda, maximizar) não refaz a cena: só a imagem.
- Os kernels da GPU de todos os motores (Ray Tracing, Render X, Tempo real, Prévia do material) são compilados ao abrir o programa, em segundo plano, e guardados no disco: da segunda vez carregam em instantes. Enquanto o kernel exato de uma cena compila, ela renderiza com um kernel pronto que tem tudo o que ela usa.
- A resolução vem de Preferências > Viewport > Qualidade > Tamanho do pixel (Automático: todo pixel; 2x numa tela com escala de 175% ou mais). A exposição e a vista de cor só refazem o tonemap.
@see viewport-shading

## Renderizar imagens e animações {#render-output}
@tags f12 renderizar imagem animacao png sequencia salvar video mp4 caminho saida
| Atalho | Ação |
|---|---|
| {key:RENDER_IMAGE} | Renderiza a imagem pela câmera da cena. |
| {key:RENDER_VIEW} | Mostra ou esconde a janela do resultado. |
| {key:RENDER_ANIMATION} | Renderiza a animação no formato da aba Saída: uma imagem por quadro ou um vídeo. |
| Propriedades > Render | Os botões Renderizar imagem e Renderizar animação, lado a lado. |
| {key:IME_SAVE_AS} | Com o mouse na janela do resultado: Salvar imagem, com o formato e as opções. |
Esc para o render. A aba Saída (Propriedades) tem a resolução, o intervalo de quadros, o caminho e o formato do arquivo, como no Blender:
- Caminho: // é a pasta do arquivo .tlend (Documentos numa cena não salva); a última sequência de # vira o número do quadro (//render/#### = render/0001.png). Sem #, o número entra no fim.
- O botão ... ao lado do caminho escolhe a pasta onde os quadros são gravados (o prefixo do nome fica; dentro da pasta do .tlend o caminho fica relativo, //...).
- Extensões de arquivo acrescenta .png, .exr...; Sobrescrever desligado pula os quadros cujo arquivo já existe.
- Vídeo: //render/ vira render/0001-0250.mp4.
Acima do aviso da câmera, a aba Render diz quantos quadros e onde a animação vai ser gravada; com saída em imagens, o botão Gravar um vídeo MP4 troca o formato (no Android, AVI). Pelo menu, Renderizar animação mostra o mesmo resumo e pede confirmação (Cancelar ou Esc não grava nada); {key:RENDER_ANIMATION} e o botão da aba começam direto. Ao terminar, a janela do resultado mostra o caminho, com Abrir a pasta no PC e Salvar uma cópia (vídeos) no Android.
@see output-formats color-management render-settings

## Formatos de saída {#output-formats}
@tags deep cryptomatte png jpeg exr openexr multilayer tiff bmp targa hdr iris dpx cineon jpeg2000 webp ffmpeg mp4 h264 avi video
Os formatos de imagem do Blender, todos gravados pelo próprio Tlender:
| Formato | Opções |
|---|---|
| PNG | BW/RGB/RGBA, 8 ou 16 bits, compressão |
| JPEG | BW/RGB, qualidade |
| BMP, Targa, Targa Raw, Iris | 8 bits |
| TIFF | 8 ou 16 bits; sem compressão, Deflate, LZW, Pack Bits |
| OpenEXR, OpenEXR MultiLayer | meia precisão ou float; codecs Nenhum, RLE, ZIPS, ZIP, PIZ |
| Radiance HDR | float (RGBE) |
| DPX, Cineon | 8 a 16 bits (DPX), log (Cineon) |
| JPEG 2000 | JP2 ou J2K, 8/12/16 bits; qualidade 100 = sem perdas |
| WebP | sem perdas |
Com OpenEXR ou OpenEXR MultiLayer, **Deep EXR** em Saída grava ao lado de cada imagem um arquivo `_deep.exr`: cada pixel guarda uma amostra por objeto que ele vê, com a profundidade (Z), para juntar renders por profundidade e recortar objetos na composição (Nuke e outros leem). Achatado, o deep dá a mesma imagem do render. A cor de um pixel é dividida entre as amostras pela cobertura (cada objeto ainda não tem a sua cor própria) e volumes entram como uma amostra só.
Com o OpenEXR MultiLayer aparece **Cryptomatte** em Saída: marque Objeto, Material ou Asset para gravar no arquivo os passes de ID (cada pixel guarda os objetos que o cobrem, com a cobertura), no formato aberto que o Blender e o Nuke leem. Níveis é quantos objetos cada pixel guarda (6 basta para quase toda cena). No Compositor, o node Cryptomatte usa os mesmos passes do render. Curvas, hair, partículas, volumes e instâncias de coleção ainda não entram nos passes.
PNG, JPEG, TIFF e os outros de 8-16 bits gravam a imagem como aparece (com a transformação de vista); EXR, HDR, DPX e Cineon gravam os valores lineares da cena, como o Blender.
FFmpeg Video grava um filme: MPEG-4 com H.264 ou H.265 (pelo Media Foundation do Windows) e AVI com Motion JPEG, PNG ou sem compressão funcionam sempre; os outros contêineres e codecs (Matroska, WebM, QuickTime, Ogg, AV1, VP9, ProRes...) precisam de um ffmpeg.exe no PATH. Qualidade (sem perdas até mínima, ou taxa de bits constante), velocidade e intervalo de keyframes.
> O H.265 precisa das Extensões de Vídeo HEVC do Windows.
@see render-output

## Gestão de cor {#color-management}
@tags aces agx filmic khronos pbr neutral raw standard look contraste punchy exposicao gama tonemap ocio
Aba Render > Gestão de cor (também na janela do resultado):
- Transformação de vista: AgX (o padrão do Blender 4+ e das cenas novas), Filmic, Khronos PBR Neutral, Padrão, Bruto, Filmic Log, Cor falsa, ACES 1.3 e ACES 2.0. São as mesmas do Blender (as LUTs da configuração OCIO dele), com o mesmo resultado. As duas ACES são as transformações de saída oficiais do ACES para monitor sRGB, como no Blender 5: não têm looks, e cores muito saturadas podem diferir do Blender em até 3 níveis de 255.
- Look: os contrastes do AgX (Punchy, Escala de cinza, Contraste muito alto... muito baixo, Contraste base) ou do Filmic (para as outras vistas).
- Exposição (em stops, antes da vista) e Gama (depois).
Mudar a vista não renderiza de novo: só refaz a imagem mostrada.
@see render-settings rendered-viewport

## Composição {#compositor}
@tags compositing compositor composicao pos render pos-processamento nodes visualizador viewer fundo backdrop saida de arquivo
A aba Compositing é o pós-render do Blender: a imagem renderizada passa por uma árvore de nodes da cena (Camadas de render > ... > Saída do grupo) antes de ser mostrada e salva.
- Abra a aba Compositing (o Compositor grande, a linha do tempo, o Editor de imagem com o Visualizador e as Propriedades) e clique em Usar nodes: nasce a árvore padrão, Camadas de render ligada à Saída do grupo e a um Visualizador.
- {key:RENDER_IMAGE} renderiza e passa pela composição; {key:RENDER_ANIMATION} grava cada quadro já composto (e os nodes Saída de arquivo gravam as suas imagens). Propriedades > Saída > Pós-processamento > Composição liga e desliga.
- Mudar um valor recalcula só o que depende dele (cada node guarda o resultado), sem renderizar de novo; o tempo da última avaliação fica no cabeçalho.
- O fundo do Compositor e o Editor de imagem (Imagem > Visualizador da composição) mostram o node Visualizador. Ctrl+Shift+clique num node liga a saída dele ao Visualizador (de novo: a próxima saída).
- A edição é a do Editor de shader: {key:NODE_ADD} adiciona (Entrada, Saída, Cor, Filtro, Recorte, Máscara, Transformação, Utilidades...), Node Wrangler, F2 renomeia, N mostra o painel do node ativo.
- Abrir um .blend (4.2 a 5.x) traz a árvore de composição da cena; o arquivo .tlend a guarda.
@see compositor-nodes render-output color-management shader-editor

## Nodes de composição {#compositor-nodes}
@tags glare bloom fog glow streaks ghosts color balance lift gamma gain cdl defocus bokeh blur lens distortion vignette denoise keying chroma kuwahara pixelate dilate erode transform crop alpha over curves
Os nodes do compositor do Blender 5.x, com os mesmos nomes, entradas e resultados:
| Grupo | Nodes |
|---|---|
| Entrada | Camadas de render (Imagem, Alfa, Profundidade, Normal, Albedo, Com ruído, Vetor), Imagem, Cor, Valor, Imagem de bokeh |
| Saída | Saída do grupo, Composto, Visualizador, Saída de arquivo |
| Cor | Mistura, Sobreposição alfa, Curvas RGB, Balanço de cor (Lift/Gamma/Gain, ASC-CDL, ponto branco), Matiz/Saturação/Valor, Brilho/Contraste, Exposição, Gama, Inverter, Rampa de cor, RGB para P&B, Posterizar, Definir alfa, Mapeamento de tons |
| Filtro | Desfoque, Desfoque bokeh, Desfoque de lente (pela profundidade), Brilho (Bloom, Fog Glow, Streaks, Ghosts, Estrela, Raios de sol), Remover ruído (OIDN), Filtro, Dilatar/Erodir, Kuwahara, Pixelizar, Desfoque vetorial |
| Recorte e máscara | Keying, Chroma key, Máscara elíptica, Máscara retangular |
| Transformação | Transformar, Escala, Mover, Girar, Recortar, Espelhar, Distorção de lente |
| Utilidades | Matemática, Separar/Combinar cor, Combinar por profundidade, Alternar, Dividir, Normalizar, Map Range, Clamp |
- Vinheta: Máscara elíptica + Desfoque, multiplicada sobre a imagem.
- O Desfoque vetorial usa o passe de vetor quando o render o tem; sem ele, a imagem passa.
@see compositor

## Motion tracking {#motion-tracking}
@tags tracking rastreamento camera tracker match move solver clipe filme video marcador klt resolver reconstrucao chao orientacao lente distorcao focal syntheyes pftrack 3dequalizer estabilizacao objeto
O Editor de clipe ({key:AREA_TYPE_CLIP}, aba Motion Tracking) rastreia um vídeo e recria a câmera dele, como o Movie Clip Editor do Blender, para o 3D se misturar com o vídeo.
- Clipe > Abrir clipe ({key:CLIP_OPEN}): um vídeo (MP4, MOV, MKV, AVI...) ou uma sequência de imagens. A cena passa a ter os quadros, a taxa e a resolução do clipe.
- **Tudo automático** (no cabeçalho): rastreia, resolve a câmera, acha o chão, monta a cena (câmera, clipe no fundo, keys), cria o plano do chão (shadow catcher), reconstrói o ambiente, estima a luz e prepara a composição. Roda em segundo plano: o programa continua livre, o cabeçalho e o aviso do canto mostram a etapa e o progresso, e Cancelar para. O resultado entra na cena de uma vez (um passo de desfazer). Rastreamento automático, Resolver e Reconstruir a cena também rodam em segundo plano.
- Trackers à mão: Ctrl+clique cria um tracker, clique seleciona (Shift soma), arrastar move o marcador (vira keyframe no quadro), arrastar no vazio ou {key:CLIP_BOX_SELECT} faz uma caixa. {key:CLIP_TRACK_FORWARD} / {key:CLIP_TRACK_BACKWARD} rastreiam a seleção, {key:CLIP_TRACK_STEP_FWD} / {key:CLIP_TRACK_STEP_BACK} um quadro, {key:CLIP_CLEAR_AFTER} / {key:CLIP_CLEAR_BEFORE} limpam o caminho, {key:CLIP_JOIN} junta, {key:CLIP_HIDE} oculta, {key:CLIP_LOCK} trava, {key:CLIP_DELETE} exclui.
- Rastreamento automático: detecta cantos bons (Shi-Tomasi) espalhados pelo quadro e rastreia o clipe inteiro com o modelo afim, repondo os que se perdem e rastreando para trás os que nascem depois.
- **Rastreio denso** (aba Rastrear, junto de Rastreamento automático): em vez dos trackers com padrão, milhares de pontos pequenos (cerca de 1.500 vivos numa grade) rastreados de quadro a quadro como no RealScan: cada ponto vai e volta (sai se não voltar a 0,35 px de onde estava) e é conferido contra uma âncora (o padrão de um quadro anterior), que tira a deriva. Dá uma câmera mais precisa (num vídeo sintético, de 0,16% para 0,09% do caminho só pela imagem); o Resolver demora mais com tantos pontos.
- **Tomada de tracking (ARCore)** (Janela > Tomada de tracking (ARCore)...): no Tlender Mobile, Abrir a câmera (ARCore) mostra a qualidade ao vivo (rastreio, pontos do ARCore, quadros por segundo, desfoque de movimento, velocidade, brilho; verde bom, laranja razoável, vermelho ruim) e Gravar grava a tomada no formato do RealScan: o vídeo H.264 da imagem do ARCore, a pose, a lente e o rolling shutter de cada quadro, o IMU, a profundidade (nos celulares que têm) e os planos. Enviar ao PC manda a tomada pelo Wi-Fi para o PC que estiver em Receber tomadas do celular (na mesma janela, no PC; ele só aceita celulares da rede local, mostra o IP de quem envia, recusa tomadas acima do Limite por tomada (8 GB por padrão) e para de receber quando a janela fecha). No PC, Abrir como clipe (ou Clipe > Abrir clipe... e o tomada.json ou o vídeo de uma tomada) já põe a lente e o rolling shutter, e o Resolver usa as poses do ARCore como base: a câmera sai em metros, com a gravidade certa.
- **Cena do ARCore** (aba Cena do editor de clipes, num clipe aberto de uma tomada do ARCore e já resolvido): o chão que o ARCore achou define o mundo (o eixo para cima, a origem e os metros: 1 unidade = 1 metro); o chão, as paredes e as mesas viram shadow catchers (Chão do ARCore, Paredes do ARCore, Mesas do ARCore); e, quando a tomada traz a estimativa de luz (luz.bin, como o RealScan grava), um Sol do ARCore na direção, cor e força da luz principal e o mundo com o HDRI do ARCore. Na Reconstrução, Profundidade do ARCore (ligado) faz a malha com a profundidade da tomada, métrica e densa onde o vídeo tem pouca textura. O Tudo automático usa o chão, os planos e a luz da tomada sozinho.
- O rastreador: Lucas-Kanade em pirâmide com os modelos do Blender (Loc, Loc e escala, Loc e rot, Loc rot e escala, Afim, Perspectiva), correlação normalizada (para quando cai abaixo da mínima) e um pré-passe que acha movimentos grandes.
- Resolver ({key:CLIP_SOLVE}): reconstrução incremental (matriz essencial, triangulação, bundle adjustment), com a focal e a distorção radial refinadas; com a focal desconhecida (0 mm) o solver a procura. Câmera parada girando (tripé) é detectada. O ponto de cada tracker é o ponto 3D reprojetado: verde abaixo de 0,5 px, ciano abaixo de 1, laranja abaixo de 2 e vermelho acima (o erro do tracker). Trackers que derivam saem da solução sozinhos. O solver começa por um par de quadros e cresce quadro a quadro para trás e para a frente até cobrir o clipe inteiro; os quadros que não dá para resolver (poucos trackers, ou trackers que não chegam à parte resolvida) aparecem em Resolver como "Quadros sem solução" com o motivo, e a câmera fica parada neles.
- Câmera parada ou só girando: o solver entra no modo tripé (sem paralaxe: os pontos não têm profundidade) e diz isso na mensagem e em Resolver, com o giro. Se ela gira menos de 5°, ou se a paralaxe é fraca demais para a focal (a varredura de focais dá quase o mesmo erro em todas), a focal não é estimada: fica a que o clipe tinha (a informada em Câmera; desconhecida continua desconhecida, e o solver usa 35 mm como palpite). Informe a focal do celular ou da lente em Câmera, ou filme andando com a câmera.
- Rolling shutter e lente (como no RealScan): o celular lê o sensor linha a linha, e com a câmera girando cada linha vê a cena num instante. O solver usa o tempo de leitura do clipe (Câmera > rolling shutter, que vem do RealScan) em cada ponto, na linha em que ele caiu; sem ele, o solver testa tempos de 8 a 33 ms nos quatro sentidos de leitura (celular deitado: de cima para baixo; em pé: as colunas do vídeo) e fica com o que encaixa claramente melhor, gravado no clipe e dito na mensagem (o render usa o mesmo, veja Rolling shutter da filmagem). Com a lente Brown, o solver usa a distorção tangencial p1 p2 do clipe em cada ponto (e refina k1 k2 k3); p1 p2 ficam como estão, porque só pela imagem eles se confundem com a focal.
- Qualidade da solução (como no RealScan): o gráfico do erro por quadro fica embaixo do clipe (Exibir > Gráfico do erro), uma barra por quadro resolvido, verde abaixo de 0,5 px, ciano abaixo de 1, laranja abaixo de 2 e vermelho acima, com a linha de 0,5 px; os quadros sem câmera têm um traço vermelho e os excluídos ficam com o fundo vermelho-escuro. Clique ou arraste nele para ir ao quadro; Shift+arrastar marca o trecho In-Out. Os pontos 3D reprojetados no clipe usam as mesmas cores. Em Resolver > Qualidade da solução: o pior quadro, quantos passam de 0,5 px, In e Out (ou In no quadro / Out no quadro), **Excluir trecho In-Out** (os quadros ficam fora da solução e a câmera passa por eles interpolada; resolva de novo), Incluir trecho In-Out, Incluir todos os quadros, e **Excluir pontos acima do limite** (oculta os trackers com erro médio acima de N px e resolve de novo; {key:CLIP_REVEAL} os mostra). Os trechos excluídos vão no arquivo.
- Objetos: em Resolver > Objetos, um objeto novo recebe os seus trackers e resolve o movimento dele visto pela câmera.
- Orientação: Automática (como no Blender, Z para cima e o chão no plano XY: o "cima" sai do que é horizontal na filmagem, a direita da câmera e o caminho dela, e a primeira câmera olha à frente, para +Y; o chão, quando há pontos nele, dá a origem e a altura, com a câmera a 1,6 m), ou Chão (3+ trackers selecionados), Origem, Eixo X / Y.
- A câmera montada mostra o vídeo como imagem de fundo sem a distorção da lente (Imagens de fundo > Sem distorção), no quadro certo, e também na vista Renderizada (No renderizado): nítido na resolução da vista, atrás do render onde só há shadow catchers ou nada, depois do upscaler e do denoiser.
- A aba Cena do painel ({key:CLIP_SIDEBAR}): Montar a cena, Plano do chão, Reconstruir a cena (uma malha densa das superfícies com as cores do vídeo; veja abaixo), Luz do vídeo (sol pela direção das sombras, céu como HDRI, grão, desfoque e balanço de cor) e Composição.
- Reconstrução (aba Cena > Reconstrução): mapas de profundidade em quadros-chave espalhados pela solução, cada um comparado com vizinhos escolhidos entre todos os quadros resolvidos (alguns graus de base), por plane sweep com correlação normalizada e agregação semi-global (as partes lisas herdam a profundidade da volta); só ficam as profundidades que outros mapas confirmam (a nuvem densa), fundidas numa grade de distância (TSDF) com os buracos pequenos fechados, a superfície extraída, os pedaços soltos tirados e as cores misturadas das vistas que veem cada ponto. Qualidade (Rascunho, Média, Alta, Máxima) preenche Quadros-chave (densidade), Largura do mapa, Planos de profundidade, Vizinhos e Resolução da malha; Suavização, Fechar buracos, Limpeza de ruído, Vistas que confirmam e Correlação mínima ajustam o resto.
@see render-layers compositor

## Camadas de render {#render-layers}
@tags view layer camada de render holdout shadow catcher sombra so a sombra so os personagens oclusao ao passes composicao tracking
As camadas de render (aba Cena do Editor de clipe, ou a árvore de composição do tracking) separam o render: Tudo, Só os objetos (os personagens sem o chão), Só a sombra (a sombra que eles fazem no chão) e Oclusão.
- Objeto > Visibilidade: Shadow catcher (só recebe sombras: o chão do vídeo) e Holdout (abre um buraco no render, o que fica na frente no vídeo).
- Os passes vão para o node Camadas de render do compositor: Máscara dos objetos, Máscara do catcher, Sombra e AO.
- O node Mesclar com o clipe (categoria Clipe) junta o render ao vídeo: distorce pela lente do clipe, aplica o desfoque e o grão do vídeo, iguala a cor e escurece o vídeo pela sombra. Os nodes Clipe de filme, Distorção do filme e Estabilização 2D também estão lá.
@see motion-tracking compositor-nodes
## Recorte na câmera {#keyplane}
@tags image plane plano de imagem recorte key filmagem camera tracking luz sombra reflexo chao area spline matte composicao card pbr albedo normal roughness metallic moge marigold
O recorte da rotoscopia (os pins, veja Rotoscopia automática) vira um plano físico na frente da câmera do tracking: a pessoa filmada entra na cena 3D, a luz 3D a ilumina, ela projeta e recebe sombra, aparece em reflexos, e os objetos 3D passam na frente ou atrás dela pela distância.
- Editor de clipe > aba Cena > **Recorte na câmera** (ou Resolver > Recorte -> plano na câmera): escolha a máscara e a camada (Todas as camadas: a máscara inteira) e clique em Recorte -> plano na câmera. O plano fica preso à câmera do tracking (filho dela), enche o enquadramento e mostra o vídeo do clipe da máscara quadro a quadro, sem a distorção da lente (como o fundo da câmera), com o alfa da máscara.
- **Distância**: da câmera até a pessoa; o que estiver mais perto passa na frente dela. A distância inicial vem do chão: onde o ponto mais baixo do recorte (o pé) toca o chão do tracking (z = 0); **Distância pelo chão** a calcula de novo no quadro atual.
- **Sombreamento**: Iluminado (Principled: a luz 3D ilumina a filmagem, que já tem a luz do lugar) ou Cor da filmagem (sem sombreamento: a câmera e os reflexos veem as cores do vídeo, a luz não conta em dobro). **Recebe sombra** (Cor da filmagem): as sombras dos objetos 3D escurecem o vídeo. **Projeta sombra**: a silhueta da pessoa faz sombra nos objetos 3D e no chão.
- **Áreas presas na cena**: Adicionar área no chão cria uma curva fechada no chão (onde a câmera o vê) que soma ao alfa do plano, então o chão do vídeo também aparece. A curva fica parada no mundo e é projetada pela câmera resolvida em cada quadro; edite os pontos no viewport 3D (Tab) e use Encaixar a área no chão para os pôr de volta em z = 0. As áreas não entram no render.
- O vídeo do plano é a imagem "keyplane:<objeto>" do material (Textura de imagem); a Saída do material tem a propriedade Emissão (Ilumina a cena, Só aparece, Só aparece, com sombra), que qualquer material pode usar.
- **Mapas PBR** (Iluminado pela cena): o recorte vira um material de verdade, com Albedo (a cor sem a luz da filmagem), Normal (a direção da superfície em cada pixel), Rugosidade e Metálico. Em Mapas PBR escolha os motores: Normal = MoGe-2 (baixado em Preferências > IA > Modelos do recorte; também no celular) ou Próprio (a silhueta inflada); Albedo e material = Marigold (só no PC: rode tools/fetch_marigold.ps1, que baixa os pesos oficiais e exporta, e instale a pasta em Preferências > IA) ou Próprio (a imagem dividida pela luz estimada nas normais, com Rugosidade e Metálico constantes). O metálico do Marigold é opcional (Metálico do Marigold): ele confunde plástico brilhante com metal, então o padrão é o valor Metálico. Escolha a Pasta, o intervalo (Início, Fim, A cada N quadros: os do meio usam os mapas do último gerado) e clique em Gerar mapas PBR: cada quadro grava f<quadro>_albedo/_normal/_roughness/_metallic.png (16 bits; Também em EXR) e o plano passa para Iluminado pela cena (mapas PBR), um Principled com os mapas (o normal pelo Mapa normal, com a Força do normal) e o alfa da máscara, que as luzes 3D iluminam de novo.
- O arquivo .tlend guarda o plano e as áreas (v104) e a pasta dos mapas PBR (v105).
@see roto-auto motion-tracking render-layers
## Rotoscopia {#rotoscoping}
@tags roto rotoscopia mascara mask spline bezier b-spline pluma feather camada mistura keyframe forma ponto rastreio planar mocha silhouette nuke roto brush homografia clipe video corner pin
O editor Rotoscopia (aba Rotoscoping) desenha máscaras sobre um clipe: escolha no cabeçalho um vídeo, uma sequência de imagens ou uma imagem (Abrir), e a máscara acompanha o quadro da linha do tempo. As máscaras são as do Blender (Mask), com o que Silhouette, Mocha e o Roto do Nuke acrescentam. {key:ROTO_SIDEBAR} abre o painel lateral (abas Recortar, Máscara, Forma e Rastreio; abre em Recortar).
- Ferramentas (barra à esquerda): Selecionar ({key:ROTO_TOOL_SELECT}), Desenhar Bézier ({key:ROTO_TOOL_BEZIER}: clique adiciona pontos, arrastar puxa as alças, clicar no primeiro ponto fecha, Enter ou botão direito termina aberta), Desenhar B-spline ({key:ROTO_TOOL_BSPLINE}: pontos de controle de uma curva suave), Pluma ({key:ROTO_TOOL_FEATHER}: arraste de um ponto para fora ou para dentro) e Automática ({key:ROTO_TOOL_AUTO}).
- Selecionar: clique num ponto (Shift soma), arraste para mover; arrastar no vazio faz uma caixa (Shift soma, Ctrl tira; {key:ROTO_BOX_SELECT}); Ctrl+clique sobre a forma insere um ponto sem mudar a curva, longe dela acrescenta um ponto à forma ativa; Shift+arrastar um ponto selecionado ajusta a pluma (como no Blender). As alças dos pontos selecionados aparecem: arrastar uma alça a deixa Alinhada.
- {key:ROTO_GRAB} / {key:ROTO_ROTATE} / {key:ROTO_SCALE} transformam a seleção (clique ou Enter confirma, botão direito ou Esc cancela); {key:ROTO_FEATHER_SCALE} escala a pluma; {key:ROTO_DELETE} exclui; {key:ROTO_CYCLIC} fecha ou abre a forma; {key:ROTO_HANDLE_TYPE} muda o tipo de alça (Livre, Automática, Vetor, Alinhada); {key:ROTO_SELECT_ALL} / {key:ROTO_DESELECT_ALL} / {key:ROTO_SELECT_INVERT} / {key:ROTO_SELECT_LINKED} selecionam.
- Pluma variável: cada ponto tem a sua largura (positiva suaviza para fora, negativa para dentro), interpolada suavemente ao longo da curva; o Decaimento da camada (Suave, Esfera, Raiz, Quadrado inverso, Aguda, Linear, Constante) dá a forma do gradiente.
- Animação: {key:ROTO_KEY_SHAPE} grava o keyframe da forma (todos os pontos da camada ativa), {key:ROTO_KEY_POINTS} só dos pontos selecionados, {key:ROTO_KEY_CLEAR} apaga. Um ponto animado grava a key sozinho quando é editado. As keys interpolam suaves (Catmull-Rom); o rodapé mostra os keyframes da camada, os quadros rastreados (azul) e as máscaras automáticas (verde), e arrastar nele muda de quadro.
- Camadas (aba Máscara): formas ou automática, com opacidade, mistura (Unir somar, Unir subtrair, Somar, Subtrair, Clarear, Escurecer, Multiplicar, Substituir, Diferença, como no Blender), Inverter, Furos (as formas da camada que se sobrepõem abrem um furo), cor, visível na vista e no render, travar.
- Exibição ({key:ROTO_OVERLAY}): só os contornos, os contornos com a máscara colorida por cima, ou a máscara em preto e branco.
- Rastreio planar (menu Rastrear, aba Rastreio): {key:ROTO_TRACK_FWD} segue para a frente o plano dentro das formas da camada ativa (como o Mocha), {key:ROTO_TRACK_BACK} para trás, {key:ROTO_TRACK_STEP} um quadro. Cada quadro recebe uma homografia (perspectiva, rotação, escala, posição) e as formas da camada vão junto; a luz que muda e oclusões parciais são toleradas, e cada quadro é conferido contra o quadro de referência para não escorregar. Corrija a forma num quadro e rastreie de novo dali. Referência neste quadro muda o quadro em que as formas são guardadas sem movê-las.
- Composição: o node Máscara (Adicionar > Máscara no Compositor) escolhe a máscara e a rasteriza no tamanho do render (ou num tamanho fixo), com pluma e desfoque de movimento (amostras e obturador). Ligue um node Imagem com o clipe e use Definir alfa ou Mistura com a máscara como fator.
- Exportar (Recortar > Usar o recorte, ou aba Máscara > Exportar; Escolher a pasta... abre o navegador; o padrão é o recorte RGBA em PNG 16 bits): a máscara em PNG 8 ou 16 bits ou OpenEXR (float), um arquivo por quadro do intervalo da máscara (# vira o número do quadro).
- O arquivo .tlend guarda as máscaras (v81); as máscaras automáticas vão para um arquivo .tlroto ao lado.
@see roto-auto compositor-nodes

## Rotoscopia automática {#roto-auto}
@tags automatica roto brush segmentacao grabcut propagar fluxo optico matting cabelo sam varinha objeto selecionar recorte key pin pins trimap vitmatte alfa sem tela verde
A ferramenta Recortar com pins ({key:ROTO_TOOL_AUTO}, a padrão do editor) recorta um objeto sozinha, como o Roto Brush do After Effects:
- **Recortar** (o painel lateral abre nele) leva em cinco passos, cada um marcado quando está feito, e a linha no alto da vista diz o próximo: 1. **Vídeo**: Abrir vídeo... (cria a máscara, a camada automática e escolhe os pins); 2. **Marcar o objeto**: clique no objeto (botão direito marca o fundo ou apaga o pin sob o mouse; Objeto / Fundo escolhe o que o clique marca, no celular também na barra de ferramentas), Tamanho do pin, Limpar os pins deste quadro; uma caixa nova troca só a caixa, os pins ficam; 3. **Propagar pelo vídeo** (<< e >>, com quantos quadros já estão recortados); 4. **Qualidade**: Rápida (só a segmentação e a borda suave), Boa (a borda fina com o ViTMatte-S, o padrão) ou Máxima (com o ViTMatte-B); se o modelo falta, o aviso diz o quê, com Baixar e Usar a Rápida; 5. **Usar o recorte**: Exportar recorte e o Recorte na câmera (o plano preso à câmera, o mesmo painel do Editor de clipe). Avançado guarda a segmentação, a borda fina e os ajustes; Forma a partir do recorte converte em forma animada.
- Arraste uma caixa em volta do objeto: a máscara do quadro é calculada na hora (numa camada automática, criada se faltar). Clique no objeto para incluir uma parte que ficou de fora; Ctrl+clique (ou Alt+clique) marca o fundo. Também dá para começar só com cliques, sem a caixa.
- {key:ROTO_AUTO_FWD} propaga a máscara para a frente até o fim do intervalo da máscara, {key:ROTO_AUTO_BACK} para trás; a barra de progresso permite cancelar (Esc). Corrija um quadro com mais cliques e propague de novo dali.
- Como funciona (sem baixar modelos): GrabCut com corte de grafo (modelos de cor do objeto e do fundo) numa resolução de trabalho e de novo na resolução cheia perto da borda; a borda vira um alfa suave por um filtro guiado pela imagem (cabelo, pelos, desfoque); de um quadro para o outro, o fluxo óptico leva a máscara e um corte de grafo numa faixa em volta dela acha a borda nova.
- Com o SAM 2 (Meta, um modelo de segmentação de vídeo) instalado, ele faz a segmentação e a propagação: segue o objeto pela memória dos quadros anteriores (forma, cor, o que é o objeto), atravessa oclusões (o quadro em que o objeto some fica vazio e ele volta quando o objeto reaparece) e a borda passa pelo mesmo filtro das bordas suaves. Um quadro mais à frente com uma caixa ou cliques novos vira outra referência (correção). Roda na GPU (DirectML, qualquer placa com DirectX 12) ou na CPU; carrega uma vez (alguns segundos).
- Recortar > Avançado > Segmentação: Automático (o SAM 2 quando instalado, senão o caminho próprio), SAM 2 ou Próprio. A linha abaixo diz o modelo e onde roda, ou o que falta. Os arquivos (ONNX Runtime, DirectML e o modelo, ~220 MB) vêm do script tools/fetch_sam2.ps1 e ficam na pasta sam2 ao lado do programa.
- Recortar > Avançado (os campos do caminho próprio só aparecem quando ele roda): resolução de trabalho, iterações, suavidade da borda, peso do quadro anterior, as faixas de busca e de refino, o raio e o detalhe das bordas suaves.
- **Pins** (o key sem tela verde): cada clique é um círculo que inclui tudo o que está dentro dele (botão direito ou Ctrl+clique: exclui, o fundo; no celular, Objeto / Fundo na barra de ferramentas); o círculo inteiro conta, não só o centro. Ctrl+roda do mouse muda o raio (do pin sob o mouse, ou dos próximos; também em Raio do pin), arrastar um pin o move e Shift+clique o apaga; o quadro é recalculado na hora.
- **Borda fina** (Recortar > Qualidade; Avançado > Borda fina): depois da segmentação, uma faixa de incerteza (trimap) em volta da borda, estreita numa borda limpa e larga onde há cabelo, pelos ou onde a segmentação ficou em dúvida, e dentro dela o alfa contínuo, guardado em 16 bits. Automático usa o ViTMatte (uma rede de matting, Apache 2.0) quando instalado, senão o caminho próprio (as cores do objeto e do fundo levadas para a faixa e o filtro guiado); Desligado deixa a borda suave de antes. O ViTMatte (~100 MB; o B, de alta qualidade, ~370 MB) é baixado pelo botão da aba ou em Preferências > IA > Modelos do recorte (key), só da fonte oficial e conferido pelo SHA-256; no celular o recorte usa o caminho próprio. Em Qualidade: a largura da faixa e o alcance do detalhe.
- Converter em forma animada transforma as máscaras em uma forma Bézier com keyframes em cada quadro (os pontos casados de um quadro para o outro), para ajustar à mão como qualquer forma.
@see rotoscoping

# Rigging {#rigging}
Armatures, pesos e restrições: tudo o que é preciso para um personagem se mexer.

## Armatures {#armatures}
@tags armature esqueleto ossos adicionar rig
{key:ADD_MENU} > Armature cria uma armature com um osso no cursor 3D. Uma armature é um objeto com ossos; cada osso tem cabeça, cauda e rolagem.
No Modo Objeto, a aba Dados da armature tem: posição de pose ou de repouso, exibir como Octaédrico, Bastão ou B-Bone, nomes, eixos, "Na frente" e as Coleções de ossos.
@see bones-edit pose-mode skinning

## Editar ossos {#bones-edit}
@tags extrudar osso modo edicao armature conectado rolagem
Com a armature ativa, {key:TOGGLE_EDIT} entra no Modo Edição dela:
| Atalho | Ação |
|---|---|
| {key:EXTRUDE} | Extruda um osso novo da cauda selecionada. |
| {key:ADD_MENU} | Adiciona um osso no cursor. |
| {key:DELETE} | Exclui os ossos selecionados. |
| {key:BONE_PARENT_SET} | Define o osso pai (conectado ou mantendo o deslocamento). |
| {key:BONE_PARENT_CLEAR} | Limpa o osso pai. |
| {key:GRAB} / {key:ROTATE} / {key:SCALE} | Move juntas; rotacionar gira a rolagem. |
Use nomes terminados em .L e .R (Braco.L, Braco.R): as ferramentas de espelho (colar espelhado, selecionar espelho) usam esses nomes. Renomear um osso renomeia os grupos de vértices e as restrições que o usam.
@see armatures pose-mode mirror

## Skinning {#skinning}
@tags pesos automaticos deformar malha ctrl p armature modificador envelope
Para a malha seguir a armature: selecione a malha, depois a armature (ativa), e aperte {key:PARENT_SET} > Deformar com armature:
- Com grupos vazios: cria um grupo por osso, sem pesos.
- Com pesos de envelope: pelo envelope de cada osso.
- Com pesos automáticos: o "heat" do Blender. Peças soltas (olhos, botões) vão para o osso mais próximo e os pesos somam 1 em cada vértice.
Em malhas grandes os pesos automáticos rodam em segundo plano: um aviso no canto inferior direito mostra o progresso e tem cancelar. A malha ganha o modificador Armature (aba Modificadores).
Se a malha estiver ativa no lugar da armature, as opções de deformar aparecem desativadas com o aviso da ordem. Se os pesos automáticos falharem, a barra de status diz o motivo (nenhum osso com Deformar, malha sem vértices).
@see weight-paint vertex-groups parenting rig-performance

## Grupos de vértices {#vertex-groups}
@tags grupo vertices peso atribuir remover
Aba Dados > Grupos de vértices de uma malha. Cada osso de deformação usa o grupo com o mesmo nome.
- Busca pelo nome, duplo clique renomeia, menu com remover vértices e excluir todos os grupos.
- No Modo Edição: Atribuir e Remover (os vértices selecionados, com o peso escolhido), Selecionar e Desmarcar.
- A contagem de vértices de cada grupo aparece na lista.
@see weight-paint skinning

## Pintura de pesos {#weight-paint}
@tags weight paint pincel peso pintar influencia
Com a malha deformada ativa, {key:MODE_POSE_TOGGLE} abre a roda de modos (Modo Pintura de pesos). As cores vão de azul (0) a vermelho (1).
- Arraste para pintar no grupo ativo. Modos do pincel: Mix, Add, Subtract e Blur.
- {key:BRUSH_RADIUS} muda o raio e {key:BRUSH_STRENGTH} a força (mova o mouse e clique).
- Ctrl + clique num osso seleciona o osso e o grupo dele.
- Ctrl + clique direito amostra o peso da superfície.
- Normalizar automaticamente mantém a soma 1 entre os ossos de deformação; Só frente pinta só os vértices virados para a vista.
- Pesos (no cabeçalho): Limitar total deixa cada vértice com os seus maiores pesos (até o limite, 4 por padrão) e Normalizar tudo faz os pesos somarem 1; ligue Só grupos de ossos de deformação para não mexer nos outros grupos.
A deformação aparece na hora: pinte com o personagem posado para ver o resultado.
- Menu Pesos (no cabeçalho da vista, ao lado de Exibir), como no Blender, sobre o grupo ativo: Normalizar tudo, Normalizar (o maior peso vira 1), Espelhar (para o outro lado de X, no grupo de nome espelhado .L / .R), Inverter, Limpar (tira os pesos até o limite), Quantizar, Níveis (deslocamento e ganho), Suavizar, Limitar total, Definir peso (o do pincel em todos os vértices) e Pesos automáticos pelos ossos. Cada item é um passo de desfazer; os mesmos comandos existem pelo nome (`paint.weight_normalize`, `paint.weight_mirror`...).
@see vertex-groups pose-mode

## Lip sync {#lip-sync}
@tags lip sync labial fala voz visema fonema dublagem boca roteiro português
Aba Dados da malha do rosto > Lip sync. A fala gravada e o texto dela viram keys nas shape keys da boca. É o único motor de lip sync do programa e funciona em português do Brasil.
- Som da fala: o arquivo de áudio da fala (até 2 minutos; uma fala por vez dá o melhor resultado). Texto da fala: o que é dito, como está no roteiro. Escreva números por extenso; vírgulas e pontos marcam as pausas.
- Quadro inicial: o quadro da cena em que o som começa (o mesmo da faixa de som no sequenciador). Força multiplica a abertura.
- Gerar keys dos visemas: o texto vira fonemas pelas regras de pronúncia, os fonemas são colocados no som (o programa mede o som a cada 10 ms e acha onde cada fonema cabe, aprendendo com a própria gravação) e cada fonema vira a forma de boca dele (visema).
- As keys são keyframes comuns no valor das shape keys, na camada de animação ativa: aparecem na Dope Sheet e no Graph Editor e podem ser movidas, apagadas e ajustadas como qualquer animação.
- Em quais shape keys: nas de visema da malha, se houver (viseme_PP, viseme_FF, viseme_DD, viseme_kk, viseme_CH, viseme_SS, viseme_nn, viseme_RR, viseme_aa, viseme_E, viseme_ih, viseme_oh, viseme_ou); senão, nas shapes ARKit do rosto (jawOpen, mouthPucker, mouthFunnel...), cada visema como uma mistura delas; sem nenhuma das duas, as chaves de visema são criadas vazias para você modelar a boca de cada uma, e as keys já ficam nelas.
- Lábios que precisam fechar (p, b, m, f, v) já estão fechados quando o som começa; as vogais abrem mais quando a voz é mais forte.
O alinhamento foi medido contra os tempos de uma voz sintética do Windows em português (erro médio de 33 ms no começo de cada fonema); com voz gravada, ruído ou música de fundo o erro pode ser maior.
@see shape-keys pose-correctives

## Captura ao vivo {#live-capture}
@tags captura ao vivo mocap rosto corpo vmc osc arkit 52 formas webcam celular rastreador take gravar latência retarget
Janela > Captura ao vivo... Recebe o protocolo VMC (mensagens OSC por UDP), o que os rastreadores de rosto e de corpo enviam: VSeeFace, XR Animator, Warudo e os apps de celular que falam VMC. O rosto chega como as 52 formas do ARKit (jawOpen, eyeBlinkLeft...) e o corpo como ossos humanoides.
- Porta UDP (39539, a de costume do VMC) e Conectar: só então a porta é aberta. No rastreador, mande para o IP deste computador e essa porta. Desconectar fecha a porta.
- Com o primeiro pacote com corpo aparece o objeto "Captura ao vivo": o esqueleto de quem envia, na pose T, com a definição de personagem.
- Personagem (corpo): um esqueleto com definição de personagem (Pose e movimento); ele segue ao vivo pelo retarget por papéis. Rosto: uma malha com shape keys com os nomes do ARKit; os valores seguem ao vivo.
- Gravar guarda cada quadro que chega; Parar e criar keys faz keys comuns numa camada de animação nova, a partir do quadro atual: no esqueleto de origem, no personagem e nas shape keys do rosto. Desfazer volta.
- O atraso mostrado é a parte do Tlender, da chegada do pacote até a pose; o atraso do rastreador e da rede não entra.
- O Tlender não rastreia a imagem da webcam sozinho: use um rastreador que envie VMC.
@see lip-sync retarget

## Corretivas por pose {#pose-correctives}
@tags corretiva pose corrective shape key pose interpolator rbf esculpir na pose cotovelo ombro
Aba Dados de uma malha > Corretivas por pose. Uma corretiva é uma shape key que conserta a deformação numa pose (o cotovelo que afina, o ombro que afunda) e só deve ligar nessa pose.
- Esculpir na pose: pose o personagem e, no Modo Objeto com a malha dele ativa, use Cópia para esculpir na pose. A cópia (nome.pose) é a malha como está agora, com a pose, as shape keys e os modificadores aplicados. Esculpa ou edite nela como a pose deve ficar, sem criar nem apagar vértices.
- Aplicar como corretiva: selecione a cópia esculpida, por último o personagem (ativo), ainda na mesma pose. A diferença vira uma shape key do personagem. Como a chave age antes do modificador Armature, o programa desfaz a deformação da pose em cada vértice: com a chave em 1 nessa pose a malha fica igual à esculpida (também com Preservar volume).
- Interpolador de pose: liga chaves a poses. Novo interpolador de pose, depois Adicionar o osso ativo para cada osso cuja rotação define a pose (o antebraço para o cotovelo; até 8 ossos). Pose neutra guarda a pose em que nada deve ligar (o repouso). Pose da chave ativa guarda a pose de agora para a shape key ativa.
- A cada quadro o programa compara a rotação desses ossos com as poses guardadas (funções de base radial): cada chave vale 1 na pose dela e 0 nas outras, e passa suave entre elas. Dobrar para o outro lado ou em outro eixo não liga a corretiva.
- Raio: até onde em volta da pose a chave fica ligada. O número ao lado de cada pose é o valor dela agora. A seta atualiza a pose com os ossos como estão.
- Se o personagem já tem um interpolador com ossos, Aplicar como corretiva já guarda a pose para a chave nova (e cria a pose neutra de repouso, se não houver).
O interpolador escreve o valor das chaves que controla; chaves fora dele seguem com as suas keys e drivers.
@see shape-keys weight-layers

## Camadas de pesos {#weight-layers}
@tags camadas de pesos skin layers skinning travar grupo transferir pesos copiar pesos voxel bind geodesic espelhar
Aba Dados de uma malha > Camadas de pesos. Sem ligar nada, os pesos funcionam como sempre.
- Usar camadas: os pesos atuais viram a camada Base. Cada camada tem os seus pesos, um interruptor, uma opacidade e uma máscara opcional. As camadas de cima cobrem as de baixo onde têm peso: uma camada com peso 1 num vértice toma o vértice inteiro; com peso 0,4, ficam 0,6 para as camadas de baixo; sem peso, a de baixo aparece. Os grupos de vértices guardam sempre o resultado (é o que deforma, o que vai para o arquivo e para os exportadores).
- A lista mostra a camada de cima primeiro. Clique para escolher a camada ativa, duplo clique para renomear; ao lado, a opacidade. Os botões criam uma camada vazia acima da ativa, removem, duplicam e movem.
- O pincel da Pintura de pesos e todo o menu Pesos (Espelhar, Suavizar, Normalizar, Limpar, Níveis, Limitar total, Pesos automáticos) agem na camada ativa. Espelhar numa camada cria o grupo do outro lado nela, sem mexer nas outras.
- Máscara da camada ativa: Do grupo ativo (a camada só age onde esse grupo tem peso), Da seleção (só nos vértices selecionados) ou Sem máscara. Uma camada com máscara aparece com [M] na lista.
- Desligar Usar camadas achata tudo: as camadas somem e os grupos ficam com o resultado.
- Travar grupo (o cadeado ao lado da lista de Grupos de vértices): o pincel e as ferramentas de pesos não mexem num grupo travado; com Normalizar automaticamente, os outros grupos enchem só o que o travado deixa.
- Transferir da outra malha: com duas malhas selecionadas, os pesos da outra vêm para a ativa pelo ponto mais próximo da superfície, com os grupos casados pelo nome (os que faltam são criados). Serve para passar os pesos de um corpo para uma roupa ou para outra resolução da malha.
- Copiar vértice e Colar nos selecionados (Modo Edição): com um só vértice selecionado, Copiar guarda os pesos dele; Colar dá esses pesos aos vértices selecionados.
- Voxel bind pelos ossos (também em Pesos, no cabeçalho da Pintura de pesos, e em Definir pai > Com voxel bind): refaz os pesos medindo a distância de cada osso por dentro da malha, numa grade de voxels. Um osso não alcança uma superfície que só vê pelo vazio: a outra perna, o braço encostado no corpo. Resolução dos voxels (64 por padrão; mais voxels separam partes mais próximas), Queda e Máximo de influências. Em malha aberta só a casca é usada.
Se a malha ganhar ou perder vértices (Modo Edição), os grupos acompanham como sempre e as camadas são refeitas como uma só camada Base com o resultado.
@see vertex-groups weight-paint

## Pintura de vértices {#vertex-paint}
@tags vertex paint cor vertice atributo de cor pintar pincel color attribute
Com uma malha ativa, {key:MODE_POSE_TOGGLE} abre a roda de modos (Modo Pintura de vértices). O pincel pinta o atributo de cor ativo da malha (Propriedades > Dados da malha > Atributos de cor); sem nenhum, o modo cria "Color", branco nos cantos.
- Ferramentas: Desenhar (modos Misturar, Adicionar, Subtrair, Multiplicar, Clarear, Escurecer, Apagar alfa, Adicionar alfa), Desfocar, Média e Borrar.
- {key:BRUSH_RADIUS} muda o raio e {key:BRUSH_STRENGTH} a força; {key:PAINT_SAMPLE} ou Ctrl + clique direito amostra a cor da superfície; {key:VPAINT_SET_COLOR} preenche tudo com a cor.
- Só frente pinta só o que está virado para a vista; Máscara de faces pinta só as faces selecionadas no Modo Edição; Acumular soma os toques no mesmo traço.
- As cores entram nos materiais pelo node Atributo de cor (vazio: o atributo ativo) e aparecem no Sólido > Cor > Atributo, na Prévia do material e no render. Os modificadores (Mirror, Subdivision, Solidify...) levam as cores junto.
- Os atributos de cor dos arquivos .blend (pintados no Vertex Paint do Blender) entram na importação.
@see viewport-shading modifiers blend-materials

## Modo Pose {#pose-mode}
@tags pose ossos animar girar posar
Com a armature ativa, {key:MODE_POSE_TOGGLE} abre a roda de modos com o Modo Pose; no Modo Pose ele volta ao Modo Objeto (no Modo Edição, {key:TOGGLE_EDIT} volta para o Pose).
- Clique seleciona ossos; os fios dos ossos aparecem através da malha.
- {key:GRAB}, {key:ROTATE}, {key:SCALE}: só os ossos sem ancestral selecionado se transformam.
- {key:CLEAR_LOCATION} / {key:CLEAR_ROTATION} / {key:CLEAR_SCALE} voltam ao repouso.
- {key:POSE_INSERT_KEY} grava keyframes, {key:POSE_DELETE_KEY} remove, {key:POSE_KEY_MENU} abre o menu de keying.
- Travas de transformação (aba Osso) impedem um eixo de mudar.
@see keyframes pose-tools bone-constraints bone-display mirror mesh-pick

## Restrições de osso {#bone-constraints}
@tags restricao ik copiar limitar damped track stretch constraint polo cadeia child of filho armature transformacao action volume distancia espaco
Aba Restrições de osso (no Modo Pose, para o osso ativo) > Adicionar restrição de osso:
| Restrição | O que faz |
|---|---|
| Inverse Kinematics | A cadeia (Comprimento da cadeia, padrão 2) alcança o alvo; o Alvo do polo e o Ângulo do polo orientam o joelho ou o cotovelo. |
| Spline IK | A cadeia segue uma curva que passa pelos ossos de controle (coluna, pescoço, cauda). |
| Copy Location / Rotation / Scale / Transforms | Copia do alvo, por eixo, com deslocamento opcional. |
| Child Of | O alvo vira um pai: Definir inverso deixa o osso onde está e daqui em diante ele segue o alvo (a troca de espaço). Canais de localização, rotação e escala escolhíveis. |
| Armature | Vários ossos pais com peso (a média das deformações deles, como num vértice). |
| Transformation | Mapeia uma faixa de um canal do alvo (localização, rotação ou escala) numa faixa de um canal do dono. |
| Action | Um canal do alvo escolhe um quadro de uma action, cuja pose se mistura à do osso. |
| Damped Track / Track To / Locked Track | Aponta um eixo para o alvo (Track To com um eixo para cima; Locked Track gira só em volta do eixo travado). |
| Stretch To | Aponta e estica até o alvo, preservando o volume. |
| Limit Location / Rotation / Scale | Limita por eixo (nascem sem limites; ligue cada eixo). |
| Limit Distance | Mantém o dono dentro, fora ou na superfície de uma esfera em volta do alvo. |
| Maintain Volume | Os outros dois eixos escalam ao contrário do eixo livre. |
- O alvo pode ser um osso desta armature, de outra armature ou um objeto (Objeto alvo).
- Espaço do dono e Espaço do alvo, como no Blender: Mundo, Pose, Local com pai e Local. As restrições novas nascem com os padrões do Blender; os limites nascem em Local.
- Cada restrição tem Influência (com botão de keyframe, e pode ter driver), pode ser desligada e reordenada.
- Inverse Kinematics tem dois solvers: Standard, o do Blender (padrão, e o que os arquivos .blend importam: o polo gira a cadeia para que os eixos X/Z do osso raiz, pelo Ângulo do polo, apontem para ele; Iterações 500; Posição e Rotação com pesos), e FABRIK, o do Tlender de antes (polo pela dobra da cadeia; arquivos antigos abrem com ele). Com o Standard, a aba Osso > Cinemática inversa de cada osso da cadeia tem Travar IK por eixo, Rigidez, Limitar (mínimo e máximo) e Estique IK (o osso só estica com Esticar ligado na restrição e Estique IK acima de zero), como no Blender. Uma cadeia perfeitamente reta não dobra sem polo (como no Blender).
- A pilha funciona como a dos modificadores: Adicionar restrição de osso abre o menu agrupado do Blender (Transformação, Rastreamento, Relação, com busca); cada painel tem a seta, o ícone do tipo, o nome editável, o olho (ligar/desligar), o menu (Aplicar, Duplicar, Copiar, Copiar para selecionados, Mover para o primeiro/último, Remover), o X e a alça de pontinhos à direita para arrastar o painel para outro lugar da pilha. A Influência fica no fim do painel, como no Blender, e o cabeçalho fica vermelho quando falta o alvo.
- Com o mouse sobre um painel: {key:MOD_APPLY} aplica (o efeito vai para os canais do osso e a restrição sai), {key:PROPS_CON_DUPLICATE} duplica, {key:MOD_DELETE} remove, {key:MOD_COPY} copia e {key:MOD_PASTE} cola (em outro osso ou objeto).
@see ik-fk object-constraints spline-ik drivers rig-evaluation pose-mode

## Restrições de objeto {#object-constraints}
@tags restricao objeto child of filho troca de espaco copiar rastrear limitar
Aba Restrições de objeto (ícone abaixo de Modificadores) > Adicionar restrição de objeto: os mesmos tipos das restrições de osso que valem para objetos inteiros (Child Of, Copy, Transformation, Action, Track To, Locked Track, Damped Track, Stretch To, limites, Limit Distance e Maintain Volume).
- O alvo é um objeto ou um osso de uma armature (escolha a armature em Objeto alvo e depois o osso).
- Espaços: Mundo ou Local (em relação ao pai).
- Um adereço na mão que troca de mão: Child Of da mão direita e Child Of da esquerda, alternando as influências com keyframes ou drivers, e Definir inverso a cada troca.
- Os painéis são os mesmos das restrições de osso: menu Adicionar agrupado, olho, menu (Aplicar, Duplicar, Copiar, Copiar para selecionados, Mover), X, arrastar pela alça e os atalhos sobre o painel. Copiar para selecionados copia para os objetos selecionados.
@see bone-constraints parenting

## Spline IK {#spline-ik}
@tags spline ik curva coluna pescoco cauda controles twist volume
Restrição no último osso de uma cadeia (coluna, pescoço, cauda). Em vez de um objeto curva, a curva é uma Bézier que passa pela cabeça dos ossos de controle da lista (da raiz à ponta, até 8).
- Comprimento da cadeia: quantos ossos, da ponta para cima.
- Tangentes e twist dos controles: o eixo Y de cada controle dá a direção da curva e girar um controle em Y torce a cadeia aos poucos. Desligado, a curva passa pelos controles suavemente, sem twist.
- Modo de escala Y: Ajustar à curva (os ossos esticam para cobrir a curva), Nenhuma ou Original do osso. Divisões iguais reparte a curva igualmente.
- Modo de escala X/Z: Nenhuma, Original do osso, Inversa ou Preservar volume (o osso afina quando estica).
- Os controles normalmente não deformam e são filhos de um osso raiz; a cadeia de deformação é filha deles ou da raiz.
@see bone-constraints rig-evaluation

## Propriedades customizadas {#custom-properties}
@tags propriedade customizada custom property ik fk switch troca controle animador
Propriedades com nome em objetos e ossos, como as do Blender: Propriedades > Objeto (ou Osso, no Modo Pose) > Propriedades customizadas > Nova propriedade.
- Tipo decimal, inteiro ou booleano; valor padrão, mín./máx. (o valor fica preso neles), mín./máx. suaves (a faixa do slider) e descrição (aparece na dica). A engrenagem edita, o X remove.
- São animáveis: keyframes como os de qualquer canal (com gravação automática, mexer no valor grava).
- Servem de controle para o animador: um driver lê a propriedade e move a influência de uma restrição (troca IK/FK, troca de espaço) ou um canal.
- O painel lateral da viewport ({key:SIDEBAR}) mostra as propriedades dos ossos selecionados no Modo Pose (e as do objeto), para o animador mexer sem abrir as abas.
- Os nomes con0, con1... são das influências das restrições.
@see drivers ik-fk keyframes

## Drivers {#drivers}
@tags driver dirigir variavel propriedade transformacao distancia rotacao corretivo
Um driver calcula o valor de um canal a partir de outros, como no Blender (sem Python). Clique com o botão direito em qualquer campo animável (localização, rotação, escala de objetos e ossos, influência de restrição, peso do Armature, propriedade customizada):
- Adicionar driver (todos os eixos ou só um), Remover driver, Abrir no editor de drivers.
- Copiar como novo driver, depois Colar driver em outro campo: o segundo campo passa a seguir o primeiro.
- Campos com driver ficam roxos.
- Digitar # e uma expressão no campo (#frame, #frame/24, #sin(frame/10)) cria um driver de expressão nele (veja Campos numéricos e contas).
O editor fica no Editor de gráficos, modo Drivers: a lista à esquerda, à direita o tipo (Média, Soma, Mínimo, Máximo ou Expressão), as variáveis e a curva.
| Variável | Lê |
|---|---|
| Propriedade única | Um canal ou propriedade de um objeto ou osso (o valor como está nas keys). |
| Canal de transformação | Localização, rotação (Euler XYZ, quatérnio ou swing e twist Y) ou escala, em espaço Mundo, Transformação (os canais), Local ou Pose. |
| Diferença de rotação | O ângulo entre as rotações de dois alvos. |
| Distância | A distância entre dois alvos. |
Mapear pela curva: a curva do driver leva o valor das variáveis (x) ao resultado (y); Ctrl+clique adiciona pontos. Erros (canal que não existe, expressão inválida) aparecem em vermelho e o canal fica como estava.
@see driver-expressions custom-properties rig-evaluation

## Expressões de driver {#driver-expressions}
@tags expressao formula python operador funcao frame pi erro
O tipo Expressão aceita as "expressões simples" do Blender, compiladas uma vez (nada de texto é lido a cada quadro):
- Números, os nomes das variáveis, frame (o quadro atual), pi, True e False.
- Operadores com a precedência do Python: ** (antes do menos unário: -2 ** 2 = -4), * / // %, + -, comparações encadeadas (a < b < c), not, and, or e a if cond else b.
- Funções: min, max, abs, floor, ceil, trunc, int, round, sqrt, pow, exp, log, sin, cos, tan, asin, acos, atan, atan2, radians, degrees, fmod, sign, clamp(x, mín, máx), lerp(a, b, t) e smoothstep(a, b, x).
- O erro mostra a coluna: "Variável desconhecida 'x' (coluna 3)". Divisão por zero no ramo escolhido é erro; no outro ramo de um if, não (1 / x if x else 0 funciona).
@see drivers

## Ordem de avaliação e ciclos {#rig-evaluation}
@tags ordem avaliacao dependencia ciclo circular desempenho grafo
Objetos, ossos e drivers são avaliados numa ordem só, calculada quando a estrutura do rig muda (pais, alvos, polos, cadeias, drivers) e guardada. Uma cadeia de IK ou Spline IK é avaliada de uma vez.
- Só o que mudou é avaliado de novo: mexer num controle reavalia ele e o que depende dele; parado, nada é calculado.
- Drivers que só leem propriedades são avaliados primeiro, em lote.
- Uma dependência circular (dois ossos que se seguem, drivers que se leem) não trava: aparece em vermelho na aba Restrições de osso, no editor de drivers e no painel lateral, e o ciclo é cortado.
@see bone-constraints drivers tips

## IK e FK {#ik-fk}
@tags ik fk trocar switch visual aplicar
Aba Osso > Ferramentas de pose:
- IK para FK: a pose resolvida pela IK vira os canais dos ossos e a IK desliga.
- FK para IK: o alvo da IK vai para a ponta da cadeia e a IK liga.
- Aplicar transformação visual: a pose com as restrições vira os canais dos ossos selecionados.
Para trocar IK/FK no meio da animação, ponha keyframes na Influência da restrição.
@see bone-constraints bake

## Exibição dos ossos {#bone-display}
@tags cor forma controle colecao ocultar ossos customizada widget rigify arame tema personalizada
- Aba Osso > Exibição na viewport: Cor do osso e, no Modo Pose, Cor da pose (como no Blender 4: um dos 20 temas ou Personalizada, com as cores normal, selecionado e ativo; a cor da pose ganha da do osso fora do Modo Edição).
- Forma de controle: as formas prontas do Tlender (círculo, quadrado, losango, seta...), com Tamanho da forma e "Só a forma".
- Forma customizada (a do Blender): Objeto escolhe uma malha ou um vazio para desenhar no lugar do osso nos Modos Pose e Objeto. O objeto costuma ficar oculto e desenha mesmo assim (os widgets do Rigify). Transformação de desenha a forma na pose de outro osso; Translação, Rotação e Escala a deslocam; "Escalar pelo comprimento do osso" mede a forma no comprimento do osso; Arame desenha só as arestas (senão as faces sólidas com o contorno); Largura do fio engrossa as linhas.
- Malhas só de arestas (arestas soltas) servem de forma e são desenhadas como fios.
- As formas também valem para clicar: o osso é selecionado pela forma desenhada (pelas linhas e, nas sólidas, pelas faces).
- Simetrizar usa o objeto espelhado (WGT-mão.L para WGT-mão.R) quando ele existe; renomear o objeto leva as formas junto e apagá-lo tira a forma dos ossos.
- Coleções de ossos (aba Dados da armature): agrupe ossos e mostre ou esconda cada coleção.
- No Modo Pose: {key:POSE_HIDE} oculta os selecionados, {key:POSE_HIDE_OTHERS} oculta os outros, {key:POSE_UNHIDE} mostra todos.
@see armatures picker bbones import-export

## Bendy Bones {#bbones}
@tags b-bone bbone curvar segmentos curva ease alca coluna braco torcao mapeamento
Um osso com mais de 1 segmento é um Bendy Bone (B-Bone): ele curva ao longo de uma Bézier da cabeça à cauda e a malha deforma junto, segmento por segmento. É o que deixa colunas, braços, caudas e bocas lisos com poucos ossos de controle.
- Aba Osso > Bendy Bones: Segmentos (1 a 32), Tamanho de exibição, Mapeamento de vértices (Reto ou Curvo, para ossos bem curvos) e a forma.
- A forma tem Curva de entrada/saída X e Z, Rolagem de entrada/saída, Escala de entrada/saída (X e Z engrossam, Y muda o comprimento dos segmentos), Ease de entrada/saída e as opções Herdar rolagem do fim e Escala no ease.
- No Modo Edição esses valores são os de repouso; no Modo Pose são os de pose, somados aos de repouso (as escalas multiplicam). Os de pose aceitam keyframes (Inserir keyframe da forma, ou autokey).
- Alças: Automática usa o pai conectado (início) e o filho conectado (fim), como uma cadeia lisa. Absoluta, Relativa e Tangente usam um osso de alça escolhido; "Usar escala" multiplica a escala e o ease pela escala local da alça.
- Armature > Exibir como B-Bone mostra uma caixa por segmento, já curvada na pose e no Modo Edição; o clique seleciona pela forma curvada. As formas de controle de um B-Bone seguem a curva.
- {key:POSE_BBONE_SIZE} no Modo Pose (e {key:BONE_BBONE_SIZE} no Modo Edição) muda o tamanho de exibição dos ossos selecionados.
> Os valores, as matrizes dos segmentos e a deformação são os mesmos do Blender. A posição de cada vértice no osso fica em cache: a cada quadro só se mistura os dois segmentos vizinhos.
@see bone-display skinning pose-mode

## Simetria X (espelho) {#mirror}
@tags espelho simetria simetrizar x mirror lado esquerdo direito l r nomes automaticos inverter extrudar bifurcado relativo
Os ossos formam pares pelo nome: "Braço.L" e "Braço.R" (também _L/_R, -L/-R, Left/Right, Esquerda/Direita). Ossos sem lado no nome (Coluna, Cabeça) são centrais e não têm par. Com uma armature no Modo Edição ou Pose, o botão de espelho no canto superior direito do cabeçalho da viewport liga a simetria X; a seta ao lado abre as opções.
No Modo Edição (Espelho X da armature, {key:ARM_MIRROR_X}):
- {key:GRAB}, {key:ROTATE}, {key:SCALE} e os manipuladores movem também o osso do outro lado, com a rolagem invertida. Se os dois lados se movem, o osso ativo comanda.
- {key:EXTRUDE} extruda os dois lados; {key:BONE_EXTRUDE_FORKED} (Extrudar espelhado) cria um par "_L"/"_R" a partir de qualquer ponta, mesmo com o espelho desligado.
- {key:ADD_MENU} fora do eixo X cria um par "Bone.L"/"Bone.R"; {key:DELETE} exclui os pares juntos; {key:BONE_PARENT_SET} e {key:BONE_PARENT_CLEAR} valem para o par (o espelho do filho vai para o espelho do pai, ou para o mesmo pai central); renomear um osso renomeia o par.
- Os campos Cabeça, Cauda e Rolagem da aba Osso também atualizam o par.
No Modo Pose (Espelho X da pose, {key:POSE_MIRROR_X}):
- Transformar um osso dá a pose espelhada ao par no mesmo movimento (um passo de desfazer). {key:POSE_INSERT_KEY}, o autokey e {key:CLEAR_LOCATION}/{key:CLEAR_ROTATION}/{key:CLEAR_SCALE} valem para os dois.
- Relativo: o par recebe só a mudança, a partir da pose que ele já tinha (útil quando os lados não estão iguais).
- A conta é exata mesmo quando os repousos do par não são imagens espelhadas (rolagens iguais, por exemplo): o espelho passa pelo repouso de cada osso.
Ferramentas (menu Armature, menu Pose e a seta do botão):
| Ferramenta | O que faz |
|---|---|
| Simetrizar ({key:ARM_SYMMETRIZE}) | Cria ou atualiza o lado oposto dos ossos selecionados: posição, rolagem, pai, conexão, deformação, restrições (alvos e polos espelhados, limites invertidos, ângulo do polo), forma, cor, coleções e travas. Com os dois lados selecionados, copia de -X para +X. |
| Nomes automáticos Esquerda/Direita | Acrescenta .L (lado +X) ou .R (lado -X) aos ossos selecionados, pela cabeça (pela cauda se a cabeça está no eixo). |
| Inverter nomes | Os selecionados trocam .L por .R; os grupos de vértices e as curvas de animação acompanham. |
> No Tlender o personagem olha para -Y, como no Blender: o lado +X é a esquerda dele.
@see bones-edit pose-mode mirror-animation pose-tools

## Sobreposições de ossos {#bone-overlays}
@tags sobreposicao overlay ossos por cima frente raio x esmaecer fade geometria transparente
A seção Ossos do popover Sobreposições (o botão com dois círculos no canto superior direito da viewport) tem as sobreposições de ossos, por vista 3D:
- Mostrar ossos: desligado, as armatures somem da vista e não pegam cliques (no Modo Edição da armature elas continuam aparecendo).
- Ossos por cima da malha: os ossos aparecem através das malhas, com as partes escondidas mais transparentes (Opacidade oculta), e ganham o clique, como o "Na frente" de cada armature, mas sem mudar o rig. Vale nos modos Objeto, Pose, Pintura de pesos e Edição da armature.
- Esmaecer geometria: no Modo Pose, as malhas ficam apagadas em direção ao fundo, e os ossos se destacam.
> O "Na frente" da aba Dados da armature continua existindo: ele desenha os ossos inteiros por cima, em toda vista.
@see viewport-overlays bone-display mesh-pick pose-mode

## Seleção pela malha {#mesh-pick}
@tags selecionar malha clicar corpo controle osso picking rig animador destaque regiao detectar
No Modo Pose, clicar na malha seleciona o osso de controle que move aquela parte do corpo, sem procurar o osso.
- Passando o mouse, a região do osso fica destacada em azul.
- Shift + clique soma à seleção; clicar de novo no mesmo ponto passa para o próximo osso que move aquela face.
- Se um osso visível estiver sob o mouse (na frente da malha, ou com Na frente / Ossos por cima ligados), o osso ganha.
- Arrastar a região com a ferramenta Mover, Rotacionar ou Escalar seleciona o controle e já o transforma.
- O botão de malha no cabeçalho do Modo Pose (ou {key:POSE_MESH_PICK}) liga e desliga a seleção pela malha para o animador.
### Preparar o rig
Na aba Dados da armature, painel Seleção pela malha:
- Selecionar ossos clicando na malha: liga o recurso neste rig (fica salvo no arquivo).
- Cada face vai para o osso de deformação de maior peso somado nos vértices dela; malhas filhas de um osso vão inteiras para ele.
- Osso de controle: o osso que um clique na região de cada osso de deformação seleciona ("(ele mesmo)" seleciona o próprio osso).
- Detectar controles: segue Copy Transforms, Copy Rotation, Child Of e os pais que não deformam (DEF > MCH > CTRL) e preenche os controles.
- Para corrigir uma região à mão: no Modo Edição da malha, selecione as faces e, na aba Dados da malha, escolha o osso e clique em Atribuir (Automático devolve as faces ao peso).
@see bone-overlays pose-mode skinning bone-constraints

## Desempenho do rig {#rig-performance}
@tags lento lag rapido gpu skinning profiler verificar rig validador influencias limite proxy animador fps pesado
Rigs grandes e malhas pesadas rodam sem travar:
- Skinning na GPU: a viewport deforma as malhas na placa de vídeo e só as matrizes dos ossos sobem a cada quadro. A cópia deformada na CPU (seleção pela malha, render, pintura) é calculada só quando alguém pede. Preferências > Viewport > Deformação por armature liga e desliga e escolhe as influências por vértice (4, 8 ou todas).
- Na GPU cada vértice segue só os seus maiores pesos, renormalizados; o render e a seleção usam todos. Verificar rig aponta os vértices acima do limite.
- O rig é reavaliado só onde algo mudou: parado, nada é refeito; mover um controle refaz só o que depende dele, e a malha só é redeformada quando um osso de deformação muda. Com vários personagens a reprodução avalia o grafo em paralelo.
### Profiler do rig
Aba Dados da armature > Profiler do rig: com o painel aberto, cada osso (FK), restrição e driver é medido. A lista mostra os mais caros primeiro (ms por avaliação e quantas vezes rodou); clique numa linha para selecionar o osso ou abrir o driver. Zerar recomeça a medição.
### Verificar rig
Aba Dados da armature > Verificar rig procura: ciclos de dependência, restrições sem alvo, drivers com erro, controles deformando a malha, ossos de deformação sem pesos, escala não uniforme em ossos de deformação, vértices acima do limite de influências, pesos que não somam 1 e grupos sem osso de deformação.
- Erros em vermelho, avisos em amarelo. Clique no item para selecionar o osso, abrir o driver ou selecionar os vértices.
- Corrigir (e Corrigir tudo): limita e normaliza os pesos, tira a deformação de controles e de ossos sem pesos, remove grupos sem osso. Cada correção é um passo de desfazer.
### Para o animador
No botão de ossos do cabeçalho da vista, Ao animar:
- Malha inteira, Malha reduzida (cerca de 1/8 dos triângulos) ou Só os ossos: o que esta vista mostra das malhas deformadas durante a reprodução e as transformações no Modo Pose.
- Pular deformação no arraste: as malhas ficam paradas enquanto você arrasta ossos e se atualizam ao soltar.
@see skinning weight-paint rig-evaluation bone-overlays preferences

## Física dos ossos {#bone-dynamics}
@tags dinamica ossos jiggle mola spring wiggle capa cabelo cauda corrente colisao capsula balancar inercia fisica rig
Ossos com Dinâmica (aba Simulação do osso, ao lado de Restrições de osso) balançam sozinhos: a cauda do osso é simulada no mundo enquanto a cabeça segue o pai, como os Wiggle Bones e o Spring Magic. Use em capas, cabelos, caudas, orelhas, antenas e correntes.
- Rigidez puxa o osso de volta à pose animada (1 segue a animação, 0 fica solto como corrente); Amortecimento e Resistência do ar tiram a velocidade; Gravidade e Vento (campos de força) empurram; Limite de ângulo é o cone em volta da direção animada.
- Inércia: 1 guarda o movimento no mundo, então quando o personagem anda, pula ou gira a capa atrasa e balança; 0 segue o pai rígido.
- Colisão: cada osso dinâmico é uma cápsula (Raio). Colidir com ossos bate nas cápsulas dos outros ossos (os que já se encostam no repouso, como o osso pai, são ignorados); Obstáculo dá uma cápsula a um osso sem dinâmica (corpo, pernas, cabeça). Colidir com malhas bate no próprio corpo (as malhas que a armature deforma, mesmo quando a capa é a mesma malha do corpo: cada cadeia ignora os triângulos com peso dos ossos dela) e nos objetos com Colisão.
- Predefinição: Suave, Capa, Cabelo, Cauda, Antena (mola) e Corrente pesada, nos ossos selecionados.
- Propriedades > Física, com a armature ativa: Física dos ossos liga nos ossos selecionados e mostra Subpassos (mais = mais estável), Iterações de colisão, Gravidade, Vento, Escala de tempo, com o que colide, a Margem, o Peso ignorado, Mostrar cápsulas, as predefinições e a lista de ossos dinâmicos.
- Cache e bake como as outras simulações: cada quadro tocado fica no cache (tocar, voltar e pular dão a mesma pose), Bake congela o intervalo. Um salto muito grande (teletransporte) recomeça a cadeia na pose animada, e nada estoura: o osso nunca anda mais de meio comprimento por subpasso e guarda o comprimento.
> Restrições em ossos dinâmicos (menos no primeiro de cada cadeia) não valem: a simulação parte das curvas do osso sobre o pai.
@see bone-simulation muscles-fat rig-performance collision force-fields rigid-bodies

## Músculos e gordura {#muscles-fat}
@tags musculo gordura tecido macio jiggle balanco flexao biceps seios barriga flacido atleta volume deslizamento pele ziva
O modificador Muscles & Fat (Deformar, depois do Armature; ou Propriedades > Física > Músculos e gordura na malha) faz músculos que incham ao flexionar e gordura que balança, pelos ossos da armature. Roda na GPU junto com o skinning.
- Cada osso de deformação tem Músculo e gordura na aba Simulação do osso. Músculo: Volume (quanto incha contraído), Flexão (quanto a dobra do osso filho para o lado do músculo o contrai), Ativação (tensão sem dobrar, animável: Inserir keyframe da ativação, ou I com o mouse em cima), Preservar volume (esticado ele afina, contraído encurta), Deslizamento da pele, Centro, Comprimento, Lado (em volta do osso) e Abertura.
- Gordura: Balanço, Frequência (alta é firme, baixa é mole), Amortecimento, Caimento (quanto ela cai quando o corpo deita ou fica de cabeça para baixo), Deslocamento máximo, e a região: Centro, Raio e Afastamento para o lado. A gordura atrasa quando o osso acelera, passa do ponto e assenta.
- Predefinições: Atleta, Gordura, Flácido, Seios, Barriga e Só músculo, nos ossos selecionados (ou em todos os que deformam). O modificador tem os fatores gerais (Músculos, Gordura, Deslizamento da pele), os Subpassos da gordura e Mostrar regiões.
- A gordura é simulada com cache e bake como as outras simulações.
@see bone-dynamics skinning rig-performance

## Simulação do osso {#bone-simulation}
@tags simulacao osso jiggle mola gordura barriga peito cadeia rabo cabelo corda orelhas antena pendurado brinco bolsa colisor influencia animated camada bake keys copiar espelho
A aba Simulação do osso (Propriedades, ao lado de Osso e Restrições de osso) mostra a simulação do osso ativo. Cada osso tem a sua: ossos diferentes do mesmo rig simulam coisas diferentes ao mesmo tempo.
- Simula: Nenhuma, Mola (jiggle), Cadeia dinâmica, Pendurado ou Só colisor. A Mola põe também a cabeça do osso numa mola em volta da cabeça animada (Frequência, Amortecimento da mola, Alcance, Caimento): ela atrasa, passa do ponto e assenta, para gordura, barriga e peito. A Cadeia e o Pendurado simulam a cauda com a cabeça presa no pai (rabo, cabelo, corda, orelhas, antena; brinco, bolsa, pingente). Só colisor dá ao osso uma cápsula que empurra os outros.
- Predefinição: as do tipo escolhido (Mola: Gordura, Barriga, Peito, Mola firme; Cadeia: Suave, Cauda, Cabelo, Corda, Orelhas, Antena, Capa, Corrente pesada; Pendurado: Brinco, Bolsa, Pingente). Movimento, Colisão (com o corpo e os colisores) e Limite de ângulo como em Física dos ossos; Músculo e gordura fica na mesma aba.
- Copiar a física: Copiar / Colar / Colar espelhado, Copiar para os selecionados (o Copy to Selected do Blender: do osso ativo para os outros selecionados; com Também nos espelhos X o par .L/.R de cada um recebe os ajustes espelhados) e Para o lado espelhado. Escolha Tudo, Só a simulação ou Só músculo e gordura. A influência de cada osso não é copiada (ela é da animação).
- Camadas: a Animated é a base, as keys. A simulação roda por cima dela: a pose animada é o alvo e o repouso das molas. Simular liga e desliga sem tocar nas keys; Influência (animável, I em cima ou o botão de key) mistura animada e simulada na armature inteira, e cada osso tem a sua (Influência, animável, na parte de cima). O olho da Simulação, ou Só a Animated, mostra só as keys para animar com calma (o cache fica guardado).
- Bake para keys: simula o intervalo da cena do primeiro quadro e grava a pose dos ossos simulados (e dos que estão abaixo deles) como keys numa camada de animação nova ("Simulação: <armature>", Override em quatérnios); a Animated não muda e o solucionador fica desligado. O peso da camada é a influência do bake; Desfazer bake apaga a camada e volta a simular. As keys já guardam a pose depois das restrições: as restrições desses ossos não se somam de novo por cima delas (com a camada a meio peso, valem pela metade; com a camada desligada, inteiras, como na Animated).
- A simulação recomeça da pose animada no primeiro quadro da cena; tocar, arrastar a linha do tempo ou pular dão sempre as mesmas poses (cache por quadro). Reiniciar esquece o cache. Solucionador (armature) tem os subpassos, a gravidade, as colisões e o cache.
- Spring bones de VRM (.vrm e glTF com VRMC_springBone) entram como Cadeia dinâmica e saem de volta no exportador glTF (veja glTF 2.0).
@see bone-dynamics muscles-fat anim-layers mirror import-gltf

## Auto-rig: meta-rig e Gerar rig {#autorig}
@tags autorig auto rig rigify mgear meta-rig metarig modulo gerar regenerar guia humano quadrupede braco perna coluna dedo cauda olho
O auto-rig monta um rig completo a partir de um esqueleto-guia, o meta-rig, como o Rigify do Blender e o mGear do Maya.
- Adicionar > Armature traz meta-rigs prontos: Humano, Humano simples, Quadrúpede, Braço, Perna, Coluna, Cauda / tentáculo, Ossos básicos, Rosto e Humano com rosto (veja Rig facial). Encaixe os ossos no personagem no Modo Edição (o espelho X ajuda).
- Cada osso pode ter um módulo (aba Osso > Módulo do rig). O módulo cobre o osso e a cadeia de filhos conectados; ossos sem módulo viram controles simples.
| Módulo | O que gera |
|---|---|
| Coluna | Torso, quadril e peito no pivô, Spline IK por eles, controles FK (IK_FK troca), B-Bones. |
| Pescoço e cabeça | Controles FK; Isolate deixa a cabeça seguir a raiz em vez do pescoço. |
| Braço / Perna | IK/FK com snap, polo, IK elástico com limite (IK_Stretch), troca de espaço, torção por B-Bones ou ossos de torção; a perna tem rotação do pé (Roll, Heel, Tip, Ball). |
| Dedo | FK com Curl (dobra o dedo inteiro); IK opcional. |
| Cauda / tentáculo | FK e Spline IK por três controles. |
| Osso simples | Um controle e o osso DEF dele. |
| Olho / mira | O olho mira um alvo, sob um alvo comum ("eyes"). |
- No Modo Edição do meta-rig, a viewport pinta cada cadeia na cor do módulo com o nome dele e mostra avisos: cadeia curta, rolagem que não segue a dobra (Corrigir rolagem resolve), cotovelo ou joelho reto sem polo dedutível.
- Gerar rig: aba Dados da armature (painel Auto-rig) ou menus Objeto / Armature / Pose. Cria a armature "RIG-<meta-rig>" com controles (sem prefixo), DEF- (os que deformam) e MCH- (mecanismo), coleções por módulo e lado ("Braço.L (IK)", "Dedos", "Torso"...), cores por lado e formas de controle. O lado R é gerado do L pelo Simetrizar.
- Os ossos DEF fazem o papel dos ORG do Rigify: misturam IK e FK e são onde os módulos filhos se prendem (um osso a menos por osso do meta-rig). Cada MCH tem motivo (a lista está no código).
- Regenerar mantém o objeto do rig: as malhas continuam ligadas (modificador e pais), os grupos dos ossos DEF guardam os pesos, as actions dos controles guardam as keys (pelos nomes), a pose, os valores das propriedades e os botões do seletor que você moveu. Sem mudança, nada é trocado.
- Depois de gerar: selecione a malha, depois o rig, e {key:PARENT_SET} > Com pesos automáticos. A seleção pela malha já vem ligada com os controles certos.
> Os módulos com Spline IK (coluna, cauda) põem as juntas DEF em divisões iguais da curva: com as proporções do meta-rig a pose de repouso não seria exata.
@see autorig-animator mirror bbones mesh-pick drivers skinning

## Auto-rig: ferramentas do animador {#autorig-animator}
@tags ik fk snap troca de espaco space switch curl rolar pe roll estique stretch isolar seletor painel n sidebar rig
Num rig gerado, o painel lateral ({key:SIDEBAR}, Modo Pose) mostra as opções do módulo dos controles selecionados.
- IK / FK: 0 é IK, 1 é FK (animável). IK -> FK põe os controles FK na pose atual e passa para FK; FK -> IK põe o controle IK e o polo na pose FK (zerando a rotação do pé) e passa para IK. Nenhum dos dois faz a pose pular.
- Snap: Só trocar, Trocar + key no quadro ou Trocar + key no intervalo (um quadro por vez, como o Rigify). A propriedade IK_FK ganha keys constantes.
- Espaço do IK / do polo: Mundo, Raiz, Torso, Peito, Cabeça (braço), Quadril (perna), Mão / Pé (polo). Com Manter a posição, o controle fica onde está na tela; com auto keying, grava o espaço antigo e a pose no quadro anterior e os novos no quadro atual.
- Estique do IK, Curl, Isolar rotação e a rotação do pé (Rolar o pé: negativo no calcanhar, até 30° na bola, depois na ponta; Calcanhar, Ponta do pé e Bola do pé somam) são propriedades animáveis.
- Selecionar controles do módulo, ou os do lado esquerdo / centro / direito (Shift soma), e a visibilidade das coleções.
- O Seletor de personagem mostra só os controles do rig, nas posições dos ossos vistos de frente. Ligue Editar para arrumar os botões (veja Seletor de personagem); Dados da armature > Reposicionar o seletor volta ao padrão e descarta a disposição editada.
@see autorig picker pose-mode custom-properties

## Painel de rig {#rig-panel}
@tags painel de rig rig layers rigify colecoes de ossos bone collections visibilidade linhas lado a lado ik fk n sidebar rigging
O painel de rig (painel lateral {key:SIDEBAR} da vista 3D > aba Painel de rig) mostra as coleções de ossos da armature em linhas, como o Rig Layers do Rigify, e embaixo a troca IK / FK.
- Cada coleção é um botão: clique mostra ou esconde os ossos dela; Shift + clique deixa só ela visível (de novo: todas); Ctrl + clique seleciona os ossos dela (Shift soma); duplo clique renomeia; botão direito abre o menu (renomear, selecionar, isolar, ao lado da anterior, mover, tirar do painel).
- Quais coleções aparecem: Propriedades > Dados da armature > Coleções de ossos, o ícone do painel em cada linha ou "Mostrar no painel de rig" da coleção ativa (com "Ao lado da anterior").
- Editar o layout (o ícone no topo do painel): setas para mover na ordem de leitura e a linha inteira para cima ou para baixo, "ao lado da anterior" (desligado: a coleção começa uma linha nova), tirar do painel; embaixo, as coleções fora do painel para pôr de volta e Nova coleção.
- Layout automático: uma linha por grupo, .L ao lado do .R, DEF e MCH fora, a raiz no fim (é o layout de um rig gerado).
- Embaixo: num rig do auto-rig, as opções dos módulos dos controles selecionados (IK / FK com snap, estique, espaços, piscar, lábios grudentos...); em outros rigs, as propriedades dos ossos selecionados (a IK_FK de um Rigify importado).
- O layout vai no .tlend (v73) e no .blend como o rigify_ui_row do Rigify (0 = fora do painel); regenerar o rig mantém o layout.
@see autorig-animator rigging-workspace custom-properties

## Rig facial {#face-rig}
@tags rosto face facial palpebras labios boca mandibula lingua sobrancelha bochecha nariz olhos piscar blink sticky zip ziper marcadores landmarks arkit facs shape keys corretivas pesos faceit rigify advanced skeleton mgear
O auto-rig tem módulos de rosto (Adicionar > Armature > Rosto ou Humano com rosto; ou Rosto > Adicionar guias do rosto num meta-rig que já existe).
| Módulo | O que gera |
|---|---|
| Mandíbula | O controle (o círculo no queixo) e o osso DEF. |
| Lábios | No osso da boca: as cadeias lip.T / lip.B dos dois lados (do meio ao canto). O lábio de cima fica com a cabeça, o de baixo segue a mandíbula, os cantos a metade. Sticky (os lábios grudam ao abrir a mandíbula, o meio solta primeiro) e Zip (fecha do canto para o meio, por lado). |
| Pálpebras | A de cima (do canto interno ao externo) e a de baixo (o mesmo nome com .B). Blink fecha o olho girando as pálpebras em volta do centro do olho: elas seguem a curva do olho. Blink_Line diz onde se encontram; Follow faz elas seguirem a rotação do olho. |
| Sobrancelha, Bochecha, Nariz | Um mestre e um ajuste por ponto; os pontos seguem o mestre, menos nas pontas. A bochecha segue o canto da boca. |
| Língua | FK com Curl. |
Cada ponto do rosto tem um controle de ajuste (coleção "Rosto (ajustes)"); os ossos DEF vão de um ponto ao outro, então a pele segue tudo sem degraus.
- Colocar pelos marcadores (painel lateral > Rosto, ou Dados da armature > Rosto): clique em 13 pontos na malha (queixo, articulação da mandíbula, meio dos lábios, canto da boca, nariz, olho esquerdo: cantos e centro, sobrancelha, bochecha). As guias se ajustam a eles (o lado direito é espelhado) e as da pele grudam na superfície. Backspace volta um marcador, Esc cancela.
- Espelhar guias: o lado direito vira o espelho do esquerdo.
- Pesos do rosto: os ossos DEF do rosto pela distância, com os lábios e as pálpebras de cima e de baixo separados pela linha onde se encontram (a boca abre sem esticar o lábio de cima); dentro do olho, o osso do olho. A cabeça cede o lugar.
- Espelhar pesos: os vértices da direita recebem os pesos da esquerda (.L para .R), o Mirror Vertex Group do Blender.
- Gerar shape keys ARKit: as 52 shape keys do ARKit (FACS) a partir das poses do rig do rosto, com valor 0. Com drivers, cada uma ganha uma propriedade com o nome dela no objeto da malha. A lista mostra cada pose no rig.
- Corretiva: uma shape key vazia dirigida pela rotação do osso ativo (eixo e ângulo): 0 em repouso, 1 no ângulo. Esculpa a forma no Modo Edição com a shape key ativa.
@see autorig face-controls shape-keys drivers rig-panel

## Controles faciais {#face-controls}
@tags controles faciais quadro joystick bonnie gui painel 2d sliders rosto arkit
O editor Controles faciais (aba Rigging, ou Animação no menu de editores) mostra os controles do rosto num quadro, como os joysticks do Bonnie ou do Joystick 'n Sliders:
- Aba Rig: um joystick por controle (sobrancelhas, olhar, bochechas, nariz, cantos e meio dos lábios, boca, mandíbula) e sliders (piscar, língua, lábios grudentos, zíper). Arraste o controle (Ctrl: passos de 0,1); duplo clique volta ao repouso. Com auto keying, soltar grava a key. Zerar o rosto e Inserir keyframe valem para todos.
- Aba Shape keys ARKit: as 52 shape keys da malha por região, como sliders (a propriedade que dirige cada uma, quando tem).
@see face-rig rigging-workspace keyframes

## Biblioteca de poses {#pose-library}
@tags biblioteca de poses pose library poses salvas miniatura aplicar espelhada ossos selecionados pipeline rigger animador
O editor Biblioteca de poses (aba Animation, ou Animação no menu de editores) mostra as poses guardadas no arquivo como miniaturas vistas pela câmera da cena:
- Guardar pose: no Modo Pose, a pose dos ossos selecionados (todos, se nenhum) vira uma pose da biblioteca, com o personagem dono e a origem: Animação (pose de um plano, feita pelo animador) ou Rigging (pose do personagem, entregue junto com o rig).
- Mostrar: Todas do arquivo, ou Do selecionado (só as poses do personagem ativo: as guardadas nele ou as que falam dos ossos dele). O filtro de origem e a busca pelo nome ajudam em bibliotecas grandes.
- Aplicar: clique na miniatura. Mistura, Espelhada e Só ossos selecionados (quando há ossos selecionados, só eles recebem a pose).
- Botão direito: aplicar espelhada, selecionar os ossos da pose, renomear, mudar a origem, atualizar a miniatura, excluir.
@see picker face-controls keyframes

## Aba Rigging {#rigging-workspace}
@tags aba rigging workspace rigger espaco de trabalho
A aba Rigging junta o que o rigger usa: a vista 3D com o painel de rig aberto no painel lateral, a Linha do tempo, o Outliner, os Controles faciais e as Propriedades. Ao entrar, o painel lateral abre no Painel de rig.
@see rig-panel face-rig face-controls workspaces

# Animação {#animation}
Keyframes, editores de animação, camadas e ferramentas para animar mais rápido.

## Keyframes {#keyframes}
@tags keyframe inserir remover auto keying menu k gravar
| Atalho | Ação |
|---|---|
| {key:INSERT_KEY} | Keyframe de localização, rotação e escala dos objetos selecionados (no Modo Pose: {key:POSE_INSERT_KEY}, dos ossos). |
| {key:DELETE_KEY} | Remove os keyframes do quadro atual. |
| {key:KEY_MENU} | Menu de keying: só localização, rotação, escala, tudo, só os canais já animados ou visual (com restrições). |
| {key:KEY_NEXT} / {key:KEY_PREV} | Próximo / anterior keyframe. |
| {key:FRAME_NEXT} / {key:FRAME_PREV} | Próximo / anterior quadro. |
| {key:PLAY} | Toca e pausa. |
Auto-keying (o botão redondo na Linha do tempo): toda transformação grava keyframes. Nas opções dele, "Só canais já animados" grava só curvas que já existem.
Os keyframes vão para a camada ativa (veja Camadas de animação).
@see timeline dope-sheet anim-layers

## Animar qualquer propriedade {#animate-properties}
@tags animar propriedade campo caixa checkbox dropdown lista enum cor material node modificador camera luz mundo render driver amarelo verde roxo laranja caminho data path
Todo campo com valor pode ser animado e receber driver, como no Blender: números, caixas de marcar, listas (dropdowns), cores, as entradas dos nodes dos materiais e do Mundo, os modificadores, a câmera, a luz e as opções do render.
| Sobre o campo | Ação |
|---|---|
| I | Insere keyframe (todos os elementos de um vetor ou cor). |
| Alt+I | Apaga o keyframe do quadro atual. |
| Shift+Alt+I | Limpa os keyframes (apaga as curvas). |
| Ctrl+D | Adiciona driver e abre o editor de drivers. |
| Ctrl+Alt+D | Remove o driver. |
| Botão direito | Inserir keyframes / keyframe único, Apagar, Limpar, Adicionar driver, Abrir no editor de drivers, Remover driver, Copiar como novo driver, Colar driver e Copiar caminho de dados. |
- A cor do campo diz o estado: amarelo num quadro com keyframe, verde animado, laranja quando o valor foi mudado e ainda não tem keyframe, roxo com driver.
- Caixas de marcar e listas recebem keyframes constantes (o valor troca de uma vez no quadro da chave), como no Blender.
- Com o Auto-keying ligado, mudar o campo grava o keyframe sozinho.
- As curvas aparecem no Dope Sheet e no Graph Editor com o nome da propriedade; as da câmera, da luz, dos modificadores e dos materiais ficam no objeto, as do render e do Mundo numa linha "Cena".
- Cada curva guarda o caminho de dados do Blender (data.energy, hide_render, modifiers["Subdivision"].levels, material_slots[0].material.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value...). Exportar e importar .blend leva as curvas e os drivers para o lugar certo no Blender (câmera, luz, árvore do material, cena, Mundo).
- No editor de drivers, a variável Propriedade única aceita a Cena como alvo e um Caminho digitado: cole o que "Copiar caminho de dados" copiou.
> Uma variável de driver lendo uma lista recebe o número do item do Tlender; o Blender numera alguns itens de outro jeito (o tipo da luz, a forma da área, Exibir como).
@see keyframes drivers dope-sheet

## Linha do tempo {#timeline}
@tags timeline tocar quadro marcador corte camera ctrl+b previa velocidade ping pong agulha caixa selecao segundos seguir
A Linha do tempo mostra os keyframes dos objetos e ossos selecionados, numa linha logo abaixo da régua.
- A régua de cima (a faixa mais escura com os números) controla a agulha: clique ou arraste ali para mudar de quadro.
- Cache de reprodução: a linha verde fina embaixo da régua marca os quadros cujos rigs já estão calculados. Com o programa parado ela enche sozinha; tocar esses quadros não recalcula IK nem constraints (só as matrizes dos ossos são guardadas, a malha é deformada como sempre). Mudar uma key apaga a linha e só os quadros que a key alcança são calculados de novo. Desliga em Preferências > Animação > Cache de reprodução.
- Na parte de baixo, clique num losango para selecionar as keys do quadro (Shift soma ou tira, Ctrl + clique fora das keys seleciona tudo antes ou depois da agulha); clique no vazio desmarca. Arrastar a partir de uma key move a seleção; arrastar no vazio faz uma caixa de seleção (Shift soma, Ctrl tira).
- {key:AE_GRAB} / {key:AE_SCALE} movem e escalam, {key:AE_DUPLICATE} duplica, {key:AE_COPY} / {key:AE_PASTE} copiam e colam, {key:TL_DELETE_KEYS} exclui, {key:AE_SELECT_LEFT} / {key:AE_SELECT_RIGHT} selecionam antes / depois do quadro atual; clique direito muda a interpolação e o tipo.
- O botão com o ícone de repetição liga o intervalo de prévia; Início e Fim mostram então o da prévia. FPS e os botões de reprodução ({key:FRAME_START}, {key:FRAME_END}).
- {key:TL_MARKER_ADD} adiciona um marcador (arraste para mover; clique direito para renomear, ir ou excluir).
- Cortes de câmera (como o Bind Camera to Markers do Blender): com o mouse na linha do tempo, no Dope Sheet, no Graph Editor ou no NLA, {key:AE_MARKER_CAMERA} liga a câmera ativa (ou a câmera selecionada, ou a da cena) ao marcador do quadro atual; se não há marcador ali, um é criado. O marcador mostra o ícone de câmera e o nome dela. A partir desse quadro a cena filma por essa câmera até o próximo marcador com câmera (antes do primeiro, vale a câmera do primeiro): ao tocar, ao arrastar a agulha, na vista da câmera (Numpad 0), no F12 e no render de animação. Mover, renomear e excluir funcionam como em qualquer marcador. Menu Marcador: Adicionar, Mover, Excluir, Renomear, Ligar câmera aos marcadores e Desligar câmera dos marcadores (os selecionados ficam sem câmera). Câmera escondida do render não entra no corte; os shots (Saída > Shots) vêm antes dos marcadores. Vai e volta no .blend (TimeMarker.camera).
- Menu Exibir (caixas como no Blender): Mostrar marcadores, Mostrar segundos ({key:AE_TOGGLE_SECONDS}: régua em segundos + quadros), Sincronizar intervalo visível (os editores de animação com a opção mostram os mesmos quadros), Só keys dos canais selecionados (desligado: as keys de todos os objetos; vale também para pular de key) e os enquadramentos.
- Menu Reprodução: Sincronia (Sincronizar com o áudio, Pular quadros ou Reproduzir todos os quadros), Áudio (volume, mudo, scrubbing), Limitar ao intervalo de quadros (a agulha não sai da prévia), Seguir o quadro atual (os editores passam a página com a agulha), repetir / ping-pong / uma vez, velocidade, intervalo de prévia, prévia em degraus (blocking) e Definir início / fim no quadro atual.
- A seta ao lado do botão de gravar (auto-keying): Adicionar e substituir ou Substituir (só troca keys que já existem no quadro), Só canais já animados e Só keys necessárias.
- Navegação, como no Blender: a roda faz zoom no tempo em volta do mouse (o quadro sob o mouse fica no lugar), Ctrl + roda rola no tempo; o botão do meio move a vista e Ctrl + botão do meio arrastando dá zoom.
@see keyframes dope-sheet

## Linha do tempo de animação {#anim-timeline}
@tags animation timeline animbot tween machine breakdown slider nudge empurrar intervalo inbetween retime stagger escalonar overlap follow through redutor key reducer smart key locator mira aim space switch pivo temporario marcador personagem cores
A Linha do tempo de animação (o editor do espaço de trabalho Animation) é a linha do tempo com as ferramentas que os animadores mais usam no AnimBot, aTools e Tween Machine do Maya e no Animaide do Blender, numa barra logo abaixo do cabeçalho. Embaixo da linha de keys de sempre há uma linha por alvo animado (os objetos ou ossos selecionados): clique numa key para selecionar as daquele alvo no quadro e arraste para movê-las.
As ferramentas trabalham nas keys selecionadas; sem seleção, nas keys do quadro atual (o slider cria uma key no quadro onde a curva não tem).
- Slider de mistura: escolha o modo e arraste a barra (clique solta um valor; Ctrl anda de 10 em 10%; botão direito ou Esc cancela; passar de 100% exagera). Tween (entre a key anterior e a próxima, como o Tween Machine), Misturar aos vizinhos, Misturar ao padrão (o valor de repouso), Empurrar / puxar (em relação à reta entre as vizinhas), Suavizar (ease: curva em S entre as vizinhas), Deslocar no tempo (os valores da própria curva mais cedo ou mais tarde) e Escalar da média.
- Keys: < e > empurram as keys N quadros ({key:ATL_NUDGE_LEFT} / {key:ATL_NUDGE_RIGHT} com o mouse na linha do tempo); +Intervalo e −Intervalo inserem ou removem quadros depois do quadro atual ({key:ATL_INBETWEEN_ADD} / {key:ATL_INBETWEEN_REMOVE}; remover só usa quadros livres); Smart key ({key:ATL_SMART_KEY}) põe uma key em cada curva animada sem mudar o formato dela; Reduzir tira as keys que a curva pode perder dentro da tolerância (porcentagem da faixa de cada curva); Em 2s refaz as keys a cada N quadros (Degraus: constantes, para o blocking); Euler tira os saltos de 360°.
- Tempo: Retime estica ou encolhe a faixa das keys selecionadas (Empurrar o resto leva junto as keys depois dela); Escalonar faz cada alvo começar N quadros depois do anterior (stagger; em actions cíclicas as keys dão a volta no ciclo); Overlap atrasa a rotação de cada osso da cadeia em relação ao pai (follow-through rápido).
- Poses: copiar, colar e colar espelhada (no Modo Pose) e Espelhar animação.
- Cores das keys: os losangos são os tipos de keyframe do Blender (keyframe, breakdown, hold, extremo, jitter). Clique dá a cor às keys; Shift + clique seleciona as keys daquela cor.
- Vista: onion skin, caminhos de movimento e o pivô temporário (gira e escala em volta do cursor 3D, posto na seleção; Shift + clique direito move o cursor; clique de novo volta o pivô).
- Locator: o osso ativo (ou o objeto) passa a seguir um locator (um empty "LOC_...") assado no espaço do mundo em todo o intervalo de reprodução: mova o locator para animar no espaço do mundo (troca de espaço rápida). Mirar cria um locator à frente do osso e o osso aponta para ele. Assar de volta grava o movimento final nas keys do próprio alvo e apaga o locator.
- Marcadores: Marcador (para todos) ou Do personagem (só do personagem ativo, em verde); Só do personagem mostra só os gerais e os do personagem ativo.
- Playblast: grava a vista sem overlays em vídeo ou imagens (veja o tópico Playblast).
@see timeline playblast pose-tools picker

## Playblast {#playblast}
@tags playblast viewport render animation video previa mp4 png saida
O Playblast (Renderizar > Playblast..., Exibir > Playblast... ou o botão na Linha do tempo de animação) grava a animação como a vista 3D a desenha, sem overlays nem gizmos, quadro a quadro: é o Viewport Render Animation do Blender.
- Formato: o da aba Saída (imagens ou vídeo), Vídeo (MPEG-4 H.264, com o som da cena) ou Imagens PNG. Os arquivos vão para o caminho da aba Saída.
- Pela câmera da cena: a imagem é o quadro da câmera na resolução da Saída (vezes a porcentagem); sem câmera, a vista como está.
- Intervalo de prévia (quando ligado) e Abrir ao terminar (abre o vídeo ou a primeira imagem no programa do sistema).
- Sólido, Aramado e Prévia do material gravam como aparecem; a vista Renderizada grava como Prévia do material. Esc cancela.
@see anim-timeline render-output

## Sequenciador e áudio {#sequencer}
@tags som audio sequenciador vse strip forma de onda waveform cortar mixer volume pan fade scrub sincronia lip sync mp3 wav flac canal solo mudo video editing
O Sequenciador ({key:AREA_TYPE_SEQUENCER}, aba Video Editing) põe sons na linha do tempo, como o Video Sequencer do Blender: canais de baixo para cima, a régua em cima (clique ou arraste para mudar de quadro, ouvindo o som) e as strips de som com o nome, a duração e a forma de onda.
- Adicionar > Som ({key:SEQ_ADD_SOUND}) ou arraste arquivos de áudio para a janela: WAV, FLAC, MP3, AAC (.m4a/.aac), WMA e, com as Extensões de Mídia da Web do Windows, Ogg Vorbis e Opus. O som entra no quadro atual, num canal livre.
- Clique seleciona (Shift soma), arrastar move (quadros inteiros; as bordas das outras strips e o quadro atual encaixam a 10 px, Ctrl inverte, {key:SEQ_SNAP_TOGGLE} liga ou desliga o encaixe), arrastar uma alça (as pontas da strip) apara, arrastar no vazio faz uma caixa. Sobreposições sobem para o próximo canal livre.
- {key:SEQ_CUT} corta no quadro atual (suave: as duas metades ainda alcançam o som inteiro pelas alças), {key:SEQ_CUT_HARD} corta duro (cada metade só guarda o seu lado). As duas metades tocam exatamente o som da strip inteira.
- {key:SEQ_GRAB} move, {key:SEQ_DUPLICATE} duplica e move, {key:SEQ_DELETE} exclui, {key:SEQ_MUTE} / {key:SEQ_UNMUTE} / {key:SEQ_MUTE_UNSELECTED} silenciam, {key:SEQ_LOCK} / {key:SEQ_UNLOCK} travam, {key:SEQ_SELECT_ALL} / {key:SEQ_DESELECT_ALL} / {key:SEQ_SELECT_INVERT} selecionam, {key:SEQ_BOX_SELECT} faz uma caixa, {key:SEQ_FRAME_ALL} enquadra tudo.
- A roda dá zoom nos quadros, Ctrl+roda passa para os lados, Shift+roda sobe e desce os canais, o botão do meio arrasta a vista e Ctrl+botão do meio dá zoom.
- Os ícones de cada canal: silenciar, travar e solo (com algum canal em solo, só os canais em solo tocam).
- O painel lateral ({key:SEQ_SIDEBAR}): na aba Strip, nome, canal, tempo e aparos, Volume e Pan com keyframes (o losango ao lado; {key:SEQ_INSERT_KEY} grava o volume das selecionadas no quadro atual), fades de entrada e saída ({key:SEQ_FADE}: meio segundo), deslocamento do som e o arquivo. Na aba Áudio, o volume, o mudo, o scrubbing e a sincronia da cena, o dispositivo de saída com os medidores e o mixdown.
- Reprodução: Sincronizar com o áudio (o padrão: o quadro segue o som e pula quadros quando a cena é pesada), Pular quadros ou Reproduzir todos os quadros (menu Reprodução da linha do tempo). Com Scrubbing, arrastar a agulha (ou andar com as setas) toca um quadro de som.
- A linha do tempo mostra a forma de onda dos sons embaixo, para sincronizar a boca (lip sync); desligue em Exibir > Forma de onda na linha do tempo no Sequenciador ou no menu Reprodução da linha do tempo.
@see timeline audio-export

## Edição de vídeo {#video-editing}
@tags video editor vse filme imagem sequencia cor texto efeito transicao cruzar wipe fade opacidade mistura alpha over transformar cortar camada de ajuste preview previa render mp4 edicao
O Sequenciador também edita vídeo, como o Video Sequencer do Blender: filmes, imagens, cores, textos e efeitos em canais, com a Prévia do sequenciador (aba Video Editing) mostrando o quadro da edição.
- Adicionar ({key:SEQ_ADD_SOUND} no Sequenciador): Filme (o som do vídeo entra como uma strip no canal de cima), Imagem, Sequência de imagens (os arquivos numerados), Cor, Texto e Camada de ajuste. Filmes e imagens entram ajustados ao quadro da cena (Ajustar: a escala da transformação, como o Blender).
- Strips de meta e de cena: Strip > Fazer meta junta as strips de imagem selecionadas numa só (os efeitos levam as entradas junto; sons ficam de fora); mover a meta move as strips dela, e Strip > Separar a meta as devolve onde aparecem. Adicionar > Cena põe a cena vista por uma câmera (Câmera da cena ou outra) ou pelo sequenciador; a prévia ainda não desenha a cena. Metas e cenas entram e saem do .blend e ficam no .tlend.
- Transição (Cruzar, Cruzar com gama, Wipe) e Efeito (Somar, Subtrair, Multiplicar, Alpha Over, Alpha Under, Mistura de cor, com duas strips selecionadas; Glow, Desfoque gaussiano, Controle de velocidade, com uma; Multicâmera mostra um canal). O efeito acompanha as entradas: ocupa a parte em que elas se sobrepõem e anda com elas.
- Cada strip tem, no painel lateral ({key:SEQ_SIDEBAR}): Composição (o modo de mistura, os 26 do Blender, e a Opacidade com keyframes; os fades de {key:SEQ_FADE} desvanecem a imagem), Transformação (posição em pixels, escala, rotação, origem, espelhar; Ajustar à tela refaz a escala), Cortar (pixels de cada borda), Cor (saturação, multiplicar, inverter os quadros) e os ajustes do tipo (a cor, o texto com tamanho, local, âncora, quebra, sombra e caixa, as entradas e o fator do efeito, o tipo e o ângulo do wipe...).
- Como no Blender, o que está embaixo de uma strip que mistura em Substituir não aparece, e as entradas de um efeito aparecem só pelo efeito. A imagem fica no espaço do sequenciador (sRGB), sem a transformação de vista.
- A Prévia do sequenciador (troque o editor de uma área, ou use a aba Video Editing) mostra o quadro atual em 100%, 50% ou 25% do tamanho; enquanto um vídeo decodifica, ela mostra o quadro que já tem.
- Renderizar: com strips de imagem e Pós-processamento > Sequenciador ligado (aba Saída), {key:RENDER_IMAGE} mostra o quadro da edição e {key:RENDER_ANIMATION} grava a edição (imagens ou vídeo com o som das strips), sem precisar de câmera.
- O arquivo .tlend guarda tudo (caminhos relativos a ele).
@see sequencer audio-export render-output

## Exportar o som {#audio-export}
@tags mixdown wav exportar audio video mp4 aac pcm ffmpeg blend
- Renderizar > Renderizar áudio grava o mixdown do intervalo da cena num WAV (taxa e canais da aba Saída).
- O vídeo do {key:RENDER_ANIMATION} leva o som: na aba Saída, FFmpeg Video > Áudio escolhe o codec (o padrão é AAC), os canais, a taxa e a taxa de bits. O MP4 do Media Foundation grava AAC (44100 ou 48000 Hz), o AVI do Tlender grava PCM e o ffmpeg.exe, quando está no PATH, grava os outros.
- O arquivo .tlend guarda os sons com o caminho relativo a ele (//sons/voz.wav). Importar e exportar .blend levam as strips de som, os sons, os canais e o áudio da cena.
@see sequencer render-output

## Actions {#actions}
@tags action clipe editor de action ciclica
Os keyframes de um objeto ficam numa action. Cada objeto tem uma action por camada de animação, escolhida em Propriedades > Objeto > Animação.
No Dope Sheet, o modo Editor de action mostra uma action só: troque de action, crie uma Nova (cópia da atual) ou desvincule. Marque Cíclica para o clipe repetir no AnimGraph e use Faixa manual para definir o começo e o fim.
As actions são os clipes do AnimGraph: Parado, Andar, Correr...
@see dope-sheet animgraph-overview

## Dope Sheet {#dope-sheet}
@tags dope sheet canais keyframes mover escalar copiar colar
O Dope Sheet mostra os keyframes de cada canal num quadro do tempo: a linha Resumo, os objetos, os ossos e cada curva.
| Atalho | Ação |
|---|---|
| Clique / arrastar | Seleciona / caixa (Shift soma). |
| {key:AE_GRAB} / {key:AE_SCALE} | Move / escala no tempo. |
| {key:AE_DUPLICATE} | Duplica. |
| {key:AE_COPY} / {key:AE_PASTE} / {key:AE_PASTE_FLIPPED} | Copiar / colar / colar espelhado (.L ↔ .R). |
| {key:AE_MIRROR} | Espelha no quadro atual. |
| {key:AE_INTERP_MENU} / {key:AE_HANDLE_MENU} / {key:AE_KEYTYPE_MENU} | Interpolação / tipo de alça / tipo de keyframe. |
| {key:AE_EASING_MENU} / {key:AE_EXTRAP_MENU} | Easing / extrapolação. |
| {key:AE_SNAP} | Encaixa no quadro inteiro. |
| {key:AE_SMOOTH} / {key:AE_CLEAN} | Suaviza / limpa keyframes redundantes. |
| {key:AE_FRAME_ALL} / {key:AE_FRAME_SELECTED} | Enquadra tudo / a seleção. |
"Só selecionados" mostra só os objetos e ossos selecionados; "Todas as camadas" mostra as keys de todas as camadas. A régua de cima move a agulha; Ctrl + clique fora das keys seleciona tudo antes ou depois dela. Os botões à direita de cada canal desligam (mute) e travam (lock); a lista de canais é a mesma do Editor de gráficos.
- Navegação, como no Blender: a roda faz zoom no tempo em volta do mouse, Ctrl + roda rola no tempo, Shift + roda (ou a roda sobre a lista da esquerda) rola os canais; o botão do meio move o tempo e os canais, Ctrl + botão do meio arrastando dá zoom.
@see graph-editor interpolation actions

## Canais de animação {#anim-channels}
@tags canais lista curvas selecionar ocultar visibilidade renomear excluir grupo osso
A lista à esquerda do Dope Sheet e do Editor de gráficos tem uma linha por objeto, osso (o grupo do Blender) e curva, com a cor da curva.
| Gesto | Ação |
|---|---|
| Clique | Seleciona só esse canal (num osso, também o osso quando "Só selecionados" está desligado; num objeto, o objeto). |
| Ctrl + clique | Soma ou tira o canal da seleção. |
| Shift + clique | Seleciona do canal ativo até esse. |
| Ctrl + Shift + clique | Num osso: seleciona só as curvas dele. |
| Duplo clique | Seleciona as keys do canal (Shift soma); em objetos e ossos, renomeia. |
| Arrastar | Caixa sobre os canais (Shift soma, Ctrl tira). |
| {key:AE_SELECT_ALL} / {key:AE_DESELECT_ALL} / {key:AE_SELECT_INVERT} | Seleciona, desmarca ou inverte os canais (com o mouse na lista). |
| {key:AE_DELETE} | Exclui as curvas selecionadas (com o mouse na lista). |
| {key:AE_HIDE} / {key:AE_HIDE_UNSELECTED} / {key:AE_REVEAL} | Editor de gráficos: oculta as selecionadas / as outras / mostra todas. |
A seta abre ou fecha o objeto ou o osso. No Editor de gráficos a caixa à esquerda mostra ou esconde a curva no gráfico (num osso ou objeto, todas as dele); à direita, M silencia e L trava a curva. A visibilidade é salva no arquivo.
@see graph-editor dope-sheet

## Editor de gráficos {#graph-editor}
@tags graph curvas f-curve alcas tween buffer normalizar selecao ocultar visibilidade
O Editor de gráficos mostra as curvas de animação (valor × tempo). A régua de cima move a agulha.
- Navegação: roda faz zoom no tempo e no valor; Ctrl + roda rola no tempo; Shift + roda rola o valor; botão do meio move a vista; Ctrl + botão do meio arrastando dá zoom (na horizontal o tempo, na vertical o valor).
- Clique num keyframe ou numa alça para selecioná-lo; o alvo sob o mouse ganha um contorno antes do clique. Keyframes e alças têm prioridade sobre a curva, com uma margem generosa.
- Clique na curva (sem arrastar) seleciona a curva inteira; arrastar a partir dela faz uma caixa. A caixa e o mover só começam depois de alguns pixels de arraste, então um clique tremido continua sendo um clique.
- Arraste um keyframe ou alça selecionado para movê-lo (Shift trava na direção). Ctrl + clique numa curva cria um keyframe ali.
- A lista à esquerda seleciona as curvas pelo nome e tem uma caixa de visibilidade por curva, osso e objeto (veja Canais de animação). {key:AE_HIDE} oculta as curvas selecionadas, {key:AE_HIDE_UNSELECTED} oculta as outras (deixa só a selecionada) e {key:AE_REVEAL} mostra todas de novo, como no Blender.
- Só curvas selecionadas: mostra no gráfico só as curvas selecionadas (clique numa curva, num keyframe ou no canal). Sem nenhuma selecionada, mostra todas.
- Normalizar mostra cada curva em -1..1 como o Blender: a faixa da curva (com o que as curvas Bézier e Back passam das keys) é escalada e centrada, então curvas com valores diferentes sobem e descem para o mesmo lugar. Enquanto você arrasta keys a escala fica congelada (a key segue o mouse) e é recalculada ao soltar; desligue Auto para deixá-la congelada. Com o intervalo de prévia ligado, só as keys dentro dele contam.
- Alças mostra as alças dos keyframes selecionados.
- Tween: leva os keyframes selecionados para entre o vizinho anterior (0) e o próximo (1); fora disso exagera.
- Guardar buffer e Trocar: guarda uma cópia das curvas (em cinza) para comparar e trocar, como as buffer curves do Maya.
- Menu Curvas (ou clique direito): interpolação, easing, alças, tipo, extrapolação, suavizar, dizimar, limpar, filtro de Euler, encaixar, espelhar e ruído (tremor de câmera). O menu Exibir tem as opções da Linha do tempo e Ocultar / Mostrar curvas.
Os atalhos do Dope Sheet também valem aqui.
- Assar som em F-curves... (menu Curvas, ou o botão direito sobre as curvas): o volume de uma faixa de frequência de um arquivo de som vira keys, uma por quadro, num canal de localização, rotação ou escala do objeto ativo, do primeiro ao último quadro da cena (como o Bake Sound to F-Curves do Blender e o Sound Effector do Cinema 4D). Frequência baixa e alta (um passa-faixa), Ataque e Liberação (quanto o envelope demora para subir e cair), Amplitude, Deslocamento e Somar ao valor atual. Assar de novo troca as keys do intervalo.
@see interpolation dope-sheet anim-channels

## Interpolação, alças e extrapolação {#interpolation}
@tags bezier linear constante easing alca extrapolacao ciclo tipo de keyframe
- Interpolação: Bézier, Linear, Constante e os easings de Robert Penner (Seno, Quadrática, Cúbica, Quártica, Quíntica, Exponencial, Circular, Back, Bounce, Elastic), cada um com entrada, saída ou os dois.
- Tipo de alça: Automática travada (padrão, sem ultrapassar os valores), Automática, Vetor, Alinhada e Livre.
- Tipo de keyframe: Keyframe, Breakdown, Hold em movimento, Extremo e Jitter (só a cor e o tamanho mudam).
- Extrapolação: Constante, Linear, Ciclo, Ciclo com deslocamento (caminhada que avança) e Ping-pong.
- Animar um ciclo: ponha Fim = 25 na linha do tempo, grave a pose nos quadros 1 e 13, copie as keys do quadro 1 para o 25 (botão direito > Copiar e, no quadro 25, Colar), selecione as keys e escolha botão direito > Extrapolação > Ciclo (na linha do tempo, no Dope Sheet ou no Graph Editor); depois volte o Fim para 24. A caixa Cíclica da action vale só para o AnimGraph. Passo a passo: [animar um ciclo curto](#start-animate).
@see graph-editor dope-sheet

## Camadas de animação {#anim-layers}
@tags camada aditiva override peso mute solo maya layer mesclar extrair
Como as anim layers do Maya. O editor Camadas de animação (espaço de trabalho Animation) mostra a pilha:
- BaseAnimation: a camada de baixo.
- Aditiva: soma deslocamentos à animação de baixo (corrigir um braço sem mexer nas keys originais).
- Override: substitui a animação de baixo pelo peso.
- Peso: de 0 a 1, com botão de keyframe (o peso é animável).
- M / S / L: mute, solo e lock (camada travada não recebe keys).
- Rotação por componente ou por quatérnio; escala multiplicativa ou aditiva.
- Membros: Adicionar selecionados, Remover selecionados e Selecionar membros.
- Mesclar junta a camada ativa na de baixo; Extrair move as curvas da seleção para uma camada nova.
Os keyframes vão para a camada ativa, e o valor gravado já considera as outras camadas: o osso fica exatamente onde você o colocou.
@see keyframes actions

## Editor NLA {#nla-editor}
@tags nla nao linear faixa strip clipe acao push down empurrar misturar substituir combinar somar subtrair multiplicar repetir escala influencia solo mudo time warp inercializacao casar osso som
O editor NLA (menu de editores, grupo Animação) monta a animação de um objeto com clipes: cada faixa é uma linha, cada strip toca uma ação num trecho de quadros. As faixas ficam em pilha, a de cima por último, e a pilha inteira fica abaixo das camadas de animação: a ação ativa do objeto (linha laranja) vale por cima dela.
- Empurrar para baixo: a ação da camada ativa vira uma strip numa faixa nova e o objeto fica livre para receber outra ação. Uma camada aditiva vira uma strip Combinar ou Somar, uma Override vira Substituir, com o peso da camada como influência.
- Faixa e Strip: criam uma faixa vazia e uma strip de uma ação no quadro atual.
- Clique seleciona a strip, arrastar move no tempo (ela para nas vizinhas) e soltar sobre outra faixa do mesmo objeto troca de faixa. Clique direito: Duplicar, Dividir no quadro atual, Editar na camada base (a ação volta a ser a ativa para você mexer nas keys) e Excluir.
- Em cada faixa: nome, mudo, solo, travar, subir, descer e excluir.
- No painel da strip: ação, início, trecho da ação, Escala (mais lenta ou mais rápida), Repetir, Invertida e Muda.
- Mistura: Substituir, Combinar (posição soma, escala multiplica, rotação gira), Somar, Subtrair e Multiplicar.
- Extrapolação: fora da strip ela segura o primeiro e o último quadro, só o último, ou nada.
- Entrada da mistura e Saída da mistura: quadros em que a influência sobe e desce sozinha. Com Influência animada você define o valor e pode pôr keys nele.
- Clipe de estúdio: Tipo de entrada Inercialização (a strip entra inteira e a diferença para a pose anterior some ao longo da Entrada da mistura, sem misturar duas poses), Time Warp (uma curva diz qual quadro da ação toca em cada quadro da cena), Casar osso (o clipe é deslocado para que o osso escolhido, por exemplo o pé, comece onde o clipe anterior o deixou) e Som (um arquivo de som que toca junto com o clipe).
Arquivos .blend com NLA são importados e exportados com as faixas e as strips.
@see anim-layers actions keyframes

## Ferramentas de pose {#pose-tools}
@tags copiar colar espelhar breakdown empurrar relaxar tween pose
No Modo Pose:
| Atalho | Ação |
|---|---|
| {key:POSE_COPY} / {key:POSE_PASTE} | Copia / cola a pose dos ossos selecionados. |
| {key:POSE_PASTE_FLIPPED} | Cola espelhado (.L ↔ .R). |
| {key:POSE_BREAKDOWN} | Breakdown: mova o mouse para ir da pose anterior (0) à próxima (1). |
| {key:POSE_PUSH} | Empurrar: exagera a pose em relação aos vizinhos. |
| {key:POSE_RELAX} | Relaxar: aproxima a pose da média dos vizinhos. |
| {key:POSE_SELECT_MIRROR} | Seleciona os ossos espelhados. |
Nas ferramentas de deslizar, Ctrl anda em passos de 10%, clique confirma e clique direito cancela. O menu Pose tem também copiar/colar, IK/FK, aplicar transformação visual e assar.
@see picker anim-layers

## Espelhar animação {#mirror-animation}
@tags espelhar animacao action inteira lado esquerdo direito meio ciclo andar correr loop deslocamento mirror flip
Espelha uma action inteira de uma vez (o colar espelhado faz uma pose só): Pose > Animação > Espelhar animação, o menu de botão direito do Dope Sheet, ou a seta ao lado da action no Action Editor. Trabalha na action da camada ativa.
- As curvas dos ossos .L passam para os .R e vice-versa; os canais que mudam de sinal do outro lado (localização X, quatérnio Y e Z) são invertidos, com as alças. Ossos centrais só invertem.
- Interpolações, easings, tipos de key, extrapolação e o modificador de ruído ficam. Propriedades (influência de restrição, parâmetros do AnimGraph) só trocam de lado.
- Espelhar duas vezes devolve a animação original.
Opções:
| Opção | O que faz |
|---|---|
| Todos / Só os selecionados | Todos os ossos, ou só os selecionados e seus espelhos. |
| Incluir o objeto e a raiz | O movimento do próprio objeto e dos ossos raiz centrais também é espelhado. |
| Nova action / Mudar esta action | Cria "Nome.espelhado" (e a põe na camada, se a original estava nela) ou muda a action no lugar. |
| Deslocamento | Quadros somados a todas as keys, com volta dentro da faixa da action. "Meio ciclo" usa metade da faixa: num ciclo de andar ou correr, o passo esquerdo vira o direito. |
> Ossos cujo repouso não é a imagem espelhada do par (por exemplo, a mesma rolagem dos dois lados) são reamostrados a cada quadro pela conta exata; a barra de status avisa quantos.
@see pose-tools mirror actions

## Seletor de personagem e biblioteca de poses {#picker}
@tags picker seletor biblioteca de poses botoes
O Seletor de personagem desenha os ossos da armature como botões: clique seleciona (Shift soma) e já entra no Modo Pose. Vistas Frente e Lado, Todos, Espelho e Key (keyframe nos selecionados).
A Biblioteca de poses, embaixo: Guardar pose guarda a pose dos ossos selecionados; escolha uma pose, ajuste Mistura (0–1) e Espelhada e aplique aos ossos selecionados. As poses aparecem como miniaturas quadradas vistas na direção da câmera da cena (da vista 3D quando não há câmera) com o personagem enquadrado, feitas em segundo plano: clique aplica, a seta no canto (ou o botão de atualizar no alto, para todas) faz a miniatura de novo, e o botão direito tem Aplicar espelhada, Atualizar a miniatura e Excluir.
### Editar a disposição
Ligue Editar (em qualquer rig, gerado ou não): a disposição automática vira botões que você arruma, e ela vai junto no arquivo .tlend.
- Clique num botão para selecioná-lo (Shift soma); arraste no vazio para selecionar vários por caixa. Arraste um botão selecionado para mover todos os selecionados; o quadradinho no canto do botão ativo redimensiona. Com Grade ligada, posições e tamanhos encaixam na grade (o passo fica ao lado).
- Botão cria um botão que seleciona todos os ossos selecionados; Um por osso cria um para cada; Rótulo cria um texto.
- Embaixo, o botão ativo: Rótulo, Forma (arredondado, retângulo, círculo, losango ou só o rótulo), Tamanho, Cor própria (senão a do lado do osso) e a lista de ossos (tirar um, Adicionar os selecionados, Trocar pelos selecionados).
- Excluir, Espelhar (.L / .R: o botão do outro lado recebe a posição espelhada, o tamanho, a forma e o rótulo; é criado se faltar), Alinhar (esquerda, centro, direita, em cima, meio, embaixo) e Distribuir (espaços iguais). Frente e Lado têm botões próprios.
- Redefinir volta à disposição automática. Cada mudança é um passo de desfazer; renomear um osso renomeia nos botões.
@keymap PICKER
@see pose-tools

## Onion skin e caminhos de movimento {#onion-motion}
@tags onion skin fantasma caminho trajetoria motion path
O botão de sobreposições de animação no cabeçalho da vista 3D:
- Onion skin (fantasmas): desenha a armature em quadros antes e depois (quantos, a cada quantos quadros, ou nos keyframes vizinhos), com opacidade ajustável.
- Caminhos de movimento: a trajetória dos objetos ou ossos selecionados, com pontos a cada quadro (maiores nos keyframes).
- Com as ferramentas de pose ligadas (Preferências > Animação > Pose e movimento) e Editar caminhos ligado, o mesmo botão mostra mais três ferramentas. Pincel de suavizar: arrastar sobre o caminho suaviza os pontos de keyframe sob o pincel (cada ponto vai para o meio dos vizinhos, com a Força escolhida) e a key daquele quadro muda na camada ativa; o primeiro e o último keyframe ficam; cada pincelada é um passo de desfazer. Alça de tempo: Alt + arrastar um ponto de keyframe para os lados leva a key para um quadro antes ou depois (um quadro a cada 10 pixels), sem passar das keys vizinhas; botão direito ou Esc cancela. Zoetrópio: as poses do personagem nos quadros vizinhos desenhadas lado a lado (quantas Poses, de quantos em quantos quadros e a Distância entre elas), para ler o espaçamento do movimento.
@see viewport-shading

## Assar animação {#bake}
@tags bake assar restricoes visual keys
O menu Pose > Assar animação grava keyframes a cada quadro a partir do resultado visual: restrições, IK e AnimGraph viram keys normais. Escolha a faixa de quadros, o passo, só os ossos selecionados ou todos, e se as restrições devem ser removidas. As keys vão para a camada ativa.
@see ik-fk anim-layers

## Definição de personagem {#character-definition}
@tags definicao personagem charmap papeis ossos mapa tlmap analisar rig humanoide quadrupede cadeias cauda vrm mixamo rigify retarget pose por arrasto opcional pose t pose a pose de referencia limites juntas joelho cotovelo massas centro de massa
Ferramenta opcional: só aparece com Preferências > Animação > Pose e movimento > Ferramentas de personagem ligado. Desligado, nada dela aparece nem roda, e a animação de sempre (keyframes, Graph Editor, Dope Sheet, NLA, IK e FK do rig) fica exatamente como é.
A definição de personagem diz o que cada osso de um rig é (quadril, coluna, braço, canela...), seja qual for o nome que o rig dá a ele. É a base das ferramentas que trabalham sobre "um personagem" em qualquer rig. Fica na aba Dados da armature, no painel Definição de personagem:
- Analisar rig: descobre os papéis sozinho. Primeiro pelos nomes (auto-rig do Tlender, Rigify, Mixamo, manequim da Unreal, VRoid, Character Creator, Biped do 3ds Max, Daz, SMPL e palavras comuns), depois pela forma do esqueleto (o quadril é onde duas pernas espelhadas e a coluna se encontram, o peito onde saem os braços, a mão onde os dedos se abrem) e pela pose de descanso (o lado pelo X; coluna deitada é quadrúpede).
- Num rig de controle (auto-rig do Tlender, Rigify) o papel fica no osso de deformação e o controle FK que o move fica anotado junto.
- Sistemas de rig reconhecidos: o Tlender descobre de onde o rig veio pelos ossos que só aquele sistema faz e sabe como posá-lo: auto-rig do Tlender, Rigify e Auto-Rig Pro (add-ons do Blender), AdvancedSkeleton (Maya), Mixamo e HumanIK (Maya, MotionBuilder, Rokoko e outras capturas), manequim da Unreal e MetaHuman, VRoid / VRM, Character Creator / iClone / AccuRig, Daz Genesis, Biped e CAT (3ds Max), SMPL, Valve / Source e MakeHuman / MPFB. O painel mostra o Sistema de rig. Num rig de controle (Auto-Rig Pro, Rigify, AdvancedSkeleton) a pose vai para os controles FK dele, o corpo anda pelo controle que carrega tudo, e um membro em IK (pela chave IK/FK do próprio rig, como o ik_fk_switch do Auto-Rig Pro) é movido pela alça de IK e pelo polo. Um rig de controle de outro sistema é achado pelas restrições: o Tlender segue as restrições do osso de deformação até o controle que o anima.
- Definir passo a passo (na tela de correspondência e na aba Pose por arrasto): para um rig que não foi reconhecido. A tela pede um osso de cada vez (quadril, peito, cabeça, braço, mão, coxa e pé de um lado): clique nele na vista 3D (Modo Pose) ou na lista. Os ossos entre os escolhidos (coluna, pescoço, clavícula, antebraço, canela e as torções), o outro lado pelo espelho e os dedos o Tlender completa. Pular este deixa um passo sem osso; Cancelar guia volta ao mapa de antes. Preparar personagem abre o guia sozinho quando faltam papéis principais.
- O relatório mostra a classe (humanoide, quase humano, quadrúpede, não humano ou mecânico), por onde foi encontrado, quantos dos 15 papéis principais têm osso e quais faltam. Em Papéis e ossos aparece a lista, com a confiança de cada um.
- A classe diz para que movimento o rig serve. Humanoide: tem todos os papéis principais, proporções de pessoa e nenhum membro a mais; movimento de pessoa serve direto. Quase humano: um bípede a que falta algo (mãos, cabeça), com membros a mais (quatro braços, cauda, asas) ou com braços e pernas fora das proporções de uma pessoa; serve com ajustes. Quadrúpede: coluna na horizontal e pernas na frente e atrás. Não humano: três ou mais pares de pernas (aranha, inseto) ou só cadeias (cobra, tentáculos); as pernas viram cadeias leg_1, leg_2... da frente para trás. Mecânico: ossos com nomes de peças de máquina (pistão, engrenagem, corrente, cabo).
- Verificar rig: no painel Verificar rig da armature aparece também a seção Definição de personagem, com a classe, o motivo dela e a lista do que conferir: papel principal que falta (com o motivo e o osso candidato), osso que não existe mais, papel em dúvida, papel só de um lado, pose de descanso que não é T nem A, mãos sem dedos, membros a mais e mapa sem limites de junta. Clicar num item seleciona o osso. Tirar do mapa os ossos que não existem corrige os papéis que apontam para ossos apagados.
- O que sobra em cadeias longas vira cadeia genérica com nome: cauda, pernas da frente de um quadrúpede, tentáculos, asas, orelhas.
- Salvar mapa e Carregar mapa gravam e leem um arquivo .tlmap, para reaproveitar em rigs com os mesmos nomes. Remover definição apaga o mapa.
- Tela de correspondência (botão no painel): abre uma janela com a silhueta do personagem (de pessoa, vista de frente, ou de quadrúpede, vista de lado) e um ponto por papel, na cor da confiança: verde é certo, amarelo é dúvida, vermelho é papel principal sem osso, cinza é papel opcional sem osso. Os dedos ficam em duas mãos ao lado do corpo. Para corrigir um papel, arraste um osso da lista da direita para cima do ponto, ou clique no ponto e use Usar osso ativo (o osso selecionado na vista 3D ou na lista); dois cliques num osso da lista também dão o osso ao papel selecionado. Limpar papel tira o osso. Um papel escolhido assim fica marcado como escolhido à mão e não muda quando o rig é analisado de novo.
- Na mesma tela: Espelhar E > D e Espelhar D > E copiam os papéis de um lado para o outro (pelo nome do osso ou, sem nome de lado, pelo lugar dele), Pôr em T-pose, Salvar mapa e Carregar mapa, e Lembrar para rigs com os mesmos nomes, que guarda o mapa na pasta de configurações: um rig sem mapa que tenha os mesmos nomes de ossos recebe esse mapa ao ser analisado, em qualquer projeto.
- Esqueletos conhecidos: o Tlender conhece as juntas dos esqueletos em que o movimento costuma vir: Kimodo SOMA (30 juntas), SMPL e SMPL-X, Mixamo, o manequim da Unreal Engine 5 e os BVH do CMU. Quando um rig sem mapa é um desses, Analisar rig usa o mapa pronto do esqueleto em vez de adivinhar (no SOMA, LeftLeg é a coxa; no Mixamo, é a canela). Na tela de correspondência, Esqueleto conhecido e Aplicar dão o mapa pronto à mão, para um rig com ossos a mais. São só tabelas de nomes: nenhum arquivo desses esqueletos vem com o Tlender, e o SMPL e o SMPL-X, que têm licença de pesquisa, servem só para ler arquivos que você já tem.
- Prévia com movimento de teste (na tela de correspondência e no painel Retarget): põe ao lado do personagem um boneco com o esqueleto SOMA dando um passo no lugar, faz dele a fonte do retarget e liga a prévia. Toque a animação e veja o personagem copiar o boneco: um papel trocado aparece na hora. O boneco é um objeto comum, que você apaga quando quiser, e a prévia se desliga no painel Retarget.
- Um VRM importado com a opção ligada já chega com o mapa humanoid do arquivo.
- Pose de referência: o painel diz em que pose o rig descansa (T, A ou outra, pelo ângulo dos braços) e guarda, para cada papel, a orientação do osso na pose T. Pôr em T-pose posa os ossos do mapa com os braços retos na horizontal e as pernas retas para baixo; Pôr em A-pose faz o mesmo com os braços 45 graus abaixo. Num rig de controle são os controles FK que recebem a pose (um membro em IK não segue; passe-o para FK antes). É uma pose comum: dá para desfazer, pôr keys e editar.
- Limites das juntas: Limites humanos dá a cada papel a faixa de movimento de uma pessoa, medida contra a pose T em três ângulos (flexão, abdução e torção): joelho e cotovelo só dobram para um lado, de 0 a 150 graus. Com um osso com papel ativo, a faixa da junta dele aparece para editar, com o ângulo de agora ao lado. O painel diz quantas juntas estão fora do limite, e Limitar a pose traz essas juntas para dentro sem mexer no resto. Os limites não agem sozinhos: a pose só muda quando você pede. Os limites de IK do osso continuam à parte.
- Massas e centro de massa: Massas padrão dá a cada parte do corpo a sua fração da massa (tabelas de medidas do corpo humano); Massas pela malha mede pelo volume da malha que os ossos deformam. Com massas, o painel mostra o centro de massa da pose atual, no espaço da armature.
O mapa é salvo no .tlend junto com a armature. Ele é só informação: não muda a avaliação do rig, as keys nem o arquivo de quem não usa.
@see autorig pose-tools picker pose-drag retarget

## Pose por arrasto {#pose-drag}
@tags pose por arrasto alcas pinos corpo inteiro ik fbik pes no chao espelho reset regiao dedos punho arrastar mao pe quadril peito cabeca cotovelo joelho opcional auto key
Ferramenta opcional: só aparece com Preferências > Animação > Pose e movimento > Ferramentas de personagem ligado. Desligado, não há aba, alça nem atalho dela, e o Modo Pose fica exatamente como sempre foi.
Com ela você posa o personagem arrastando a mão, o pé, o quadril, o peito ou a cabeça, e o corpo inteiro acompanha. O que sai é uma pose comum: rotações nos ossos (e a posição do quadril), como a que você faria girando osso por osso, e com o Auto Key ligado keyframes comuns na camada ativa, editáveis no Graph Editor, no Dope Sheet e no NLA.
- Entre no Modo Pose e abra a aba Pose por arrasto do painel lateral da vista 3D (N). Se o rig ainda não tem definição de personagem, Preparar personagem analisa o rig e põe os limites humanos e as massas padrão (uma vez; fica no rig).
- Marque Pose por arrasto: as alças aparecem sobre o personagem. Lado esquerdo em tom quente, direito em tom frio, meio em amarelo. As alças menores são as dicas de cotovelo e joelho.
- Arrastar uma alça move aquela parte e o corpo cede o que for preciso. Alt + arrastar gira a alça no lugar (a mão, o pé, a cabeça para olhar, o quadril). Botão direito ou Esc cancela e a pose volta. Cada arrasto é um passo de desfazer.
- Clicar numa alça prende ou solta (ela vira um quadrado). Uma alça presa não sai do lugar enquanto as outras são arrastadas; mão, pé e cabeça presos também mantêm a orientação. Travar os dois pés e Soltar tudo ficam na aba.
- Dica de cotovelo ou de joelho: arraste para escolher para onde o membro dobra; a mão ou o pé fica onde está.
- Pés no chão (ligado): o pé que está no chão fica plantado enquanto outra parte é arrastada, o quadril desce se a perna não alcança e nenhum pé passa abaixo da Altura do chão.
- Tronco firme (ligado): arrastando um pé ou uma mão, o quadril e o peito mantêm a direção que tinham e o membro dobra; um pé que passa do alcance da perna para no limite dela em vez de girar o corpo, e uma mão só gira o tronco o que precisar para chegar. Com o rig de controle, a ferramenta também é mais leve: o rig inteiro só é recalculado quando um controle depende do que acabou de ser escrito.
- Espelho ao vivo: a alça do outro lado acompanha, espelhada em X.
- Limites das juntas (ligado): valem os limites da Definição de personagem. Com o pé plantado e os limites ligados, agachar reto para baixo para quando o tornozelo chega ao limite, como numa pessoa; leve o quadril um pouco para trás ou desligue os limites.
- Equilíbrio: mantém o centro de massa sobre os pés plantados. Dedos acompanham: os dedos também cedem quando a mão é arrastada.
- Espelhar a pose: copia um lado para o outro ou inverte a pose inteira.
- Reset por região (corpo todo, braço, perna, coluna, pescoço e cabeça, dedos de cada mão): para a pose de Referência (pose T), para o Descanso do rig ou para a Key anterior (a pose do último keyframe antes do quadro atual).
- Dedos: Mão aberta, Relaxada, Punho, Apontar, Pinça e Agarrar, para uma mão ou as duas, com Peso (0,5 de Punho é meio punho).
- Num rig de controle (o auto-rig do Tlender, um Rigify importado) a pose vai para os controles, e as keys do Auto Key também: os controles FK do membro que está em FK, o controle de IK e o polo do membro que está em IK, o torso para o quadril. Os ossos internos do rig não recebem keys. A seção Rig de controle da aba tem: Respeitar IK do rig (ligado: o membro em IK continua em IK e a ferramenta move o controle de IK e o polo, sem trocar o modo do rig), Assar nos ossos (os ossos de deformação também recebem a pose e as keys, para a pose valer sem o rig) e Passar membros para FK (põe em FK o que o rig tem em IK, mantendo a pose). No auto-rig, a coluna que está na curva (IK_FK 0 no torso) fica como está e o corpo se ajusta pelo torso, braços e pernas; com a coluna em FK ela também cede. No Rigify, no Auto-Rig Pro e no AdvancedSkeleton o membro em IK é movido pela alça de IK do próprio rig (foot_ik.L, c_foot_ik.l, IKLeg_L...) e pelo polo.
- Seletor de personagem e Painel de rig: com a ferramenta ligada, Alt + clique num botão do Seletor de personagem prende ou solta a alça daquele controle (um controle FK, o controle de IK da mão ou do pé, o polo, o torso) e o botão preso ganha uma moldura escura; o clique sem Alt seleciona como sempre. A aba Painel de rig tem a caixa Alças de pose por arrasto e, num rig de controle, Respeitar IK do rig. As alças aparecem com a cor que o rig dá ao controle.
- Onde a ferramenta aparece em cada modo de interface (só com as ferramentas de pose ligadas e uma armature no Modo Pose): um botão na barra de ferramentas da vista 3D (T), que no perfil Maya é a Tool Box; no perfil Maya, botões no fim da aba Animation da Shelf (Pose por arrasto, Travar os dois pés, Soltar tudo) e, no Channel Box, a alça escolhida (qual é, Preso, e a posição dela); uma entrada no fim do menu Pose; e, em qualquer perfil, o botão direito numa alça abre o menu dela (Prender ou Soltar, Espelhar este lado para o outro, Voltar a região à pose de referência, Travar os dois pés, Soltar tudo). Os menus, botões e atalhos de animação que já existiam ficam onde estavam.
- Travas no tempo (na mesma aba): escolha o pé ou a mão em Prender, o Início, o Fim e a Transição, e Travar no intervalo prende essa parte onde ela está no quadro de Início até o quadro de Fim, com o corpo se ajustando quadro a quadro (os limites das juntas valem); um pé que deslizava fica parado. Alcance: depois de arrastar a mão ou o pé num quadro, o Alcance leva essa mudança para os quadros em volta, diminuindo suavemente até o Raio. Os dois gravam keys comuns numa camada aditiva chamada Travas, criada quando não existe: o peso da camada mistura a correção com a animação de baixo, que não muda, e apagar a camada desfaz. Num rig de controle as keys vão para os controles.
O rosto fica fora: mandíbula e olhos não entram, a cabeça só vira. Os pinos e as opções valem para a sessão e não vão para o arquivo.
@see character-definition pose-tools anim-layers keyframes

## Retarget {#retarget}
@tags retarget retargetar animacao outro personagem mocap captura fonte alvo papeis cadeias escala quadril pes maos contato de pe deslizar camada previa opcional
Ferramenta opcional: só aparece com Preferências > Animação > Pose e movimento > Ferramentas de personagem ligado. Desligado, o painel não existe e nada dela roda.
O retarget passa a animação de um personagem para outro, mesmo que os rigs tenham nomes de ossos, orientações de ossos, proporções e números de ossos diferentes. Os dois precisam de uma definição de personagem (Analisar rig). O painel Retarget fica na aba Dados da armature, abaixo de Definição de personagem; a armature do painel é o alvo.
- Fonte: escolha a armature que tem o movimento (um clipe importado, outro personagem). Se ela não tem definição de personagem, Analisar a fonte resolve.
- Como funciona: cada osso do alvo recebe o giro que o osso de mesmo papel da fonte fez a partir da pose T, então a pose de descanso de cada rig (T ou A) e a rolagem dos ossos não importam. A coluna, o pescoço e as cadeias de mesmo nome (uma cauda) funcionam com números de ossos diferentes: o giro é distribuído ao longo da cadeia. O quadril se desloca na proporção da altura do quadril de cada um.
- Pés pelo alcance (ligado): depois das rotações, os pés vão exatamente aonde os pés da fonte estão, na escala do alvo, e as pernas se ajustam. É o que mantém os pés no lugar quando as pernas têm outra proporção.
- Mãos: Como a rotação deixar; Alcance a partir do ombro (padrão: a mão fica na mesma direção e na mesma fração do alcance do braço que na fonte); Lugar no espaço (para mãos que tocam o chão ou um objeto).
- Segurar pés em contato (ligado): um pé baixo e parado fica preso onde pisou enquanto o contato dura, e não desliza. Ao sair do chão, o que sobrou some em poucos quadros.
- Não atravessar o chão (ligado): nenhum tornozelo desce abaixo da altura que tem com o pé no chão.
- Dedos: retargeta os dedos quando os dois rigs têm. Limites das juntas: faz valer os limites do alvo no ajuste dos pés e das mãos (desligado por padrão, para o clipe entrar como é).
- Prévia: mostra o alvo na pose retargetada do quadro atual, sem keys; mude de quadro ou toque a animação para ver. Desligar devolve a pose de antes. Pôr a fonte ao lado move o objeto da fonte para o lado do alvo, para ver os dois juntos.
- Passar o rig para FK (só num rig de controle): antes de gravar, passa para FK os membros e a coluna que o rig tem em IK, mantendo a pose, para que todas as juntas recebam o movimento. Desligado, o rig fica como está: os membros em IK são levados pelos controles de IK, e o que o rig não deixa posar (a coluna do auto-rig no modo de curva) fica como estava; o relatório do painel diz quantas juntas ficaram de fora.
- Retargetar para uma camada nova: grava o trecho de Início a Fim (de Passo em Passo quadros) numa camada de animação nova com o nome da fonte. São keys comuns de rotação (e de posição no quadril), editáveis no Graph Editor e no Dope Sheet; o peso da camada mistura o resultado com o que está embaixo, e apagar a camada desfaz tudo. Num rig de controle (auto-rig do Tlender, Rigify) as keys vão para os controles.
Com proporções iguais o resultado é o da fonte, junta por junta. Com proporções diferentes os pés e as mãos ficam nos seus alvos e as juntas do meio (joelhos, cotovelos) ficam onde o comprimento dos ossos do alvo permite.
@see character-definition pose-drag anim-layers keyframes bvh

## BVH (captura de movimento) {#bvh}
@tags bvh mocap captura de movimento importar exportar clipe json contatos pes retarget arrastar arquivo opcional
Ferramenta opcional: só aparece com Preferências > Animação > Pose e movimento > Ferramentas de personagem ligado. Desligado, as entradas de BVH não existem.
O BVH é o formato de texto dos clipes de captura de movimento: um esqueleto e uma linha de números por quadro. Com as ferramentas ligadas, Arquivo > Importar e Arquivo > Exportar ganham a entrada Captura de movimento BVH (.bvh), o painel Retarget ganha Importar BVH e Exportar BVH, e dá para soltar um arquivo .bvh na janela.
- Importar: o clipe vira uma armature nova, com o nome do arquivo, um osso por junta e keys comuns (rotação em toda junta, posição nas juntas que têm canais de posição). O arquivo costuma vir em centímetros e com Y para cima; o Tlender converte para metros e Z para cima (a escala é adivinhada pelo tamanho do esqueleto).
- Com um personagem com definição de personagem como alvo (a armature ativa, ou a do painel Retarget): se o clipe é de outro rig, a armature do clipe é analisada, vira a fonte do retarget e o clipe é retargetado para o personagem numa camada nova; se o clipe é do mesmo rig (as juntas têm os nomes dos ossos do personagem), as keys vão direto para ele, numa camada nova. Tudo é um passo de desfazer.
- JSON ao lado: um arquivo com o mesmo nome e extensão .json traz o que o BVH não leva: fps, número de quadros, esqueleto de origem e os contatos dos pés por quadro. Quando existe, o retarget usa esses contatos para segurar os pés.
- Exportar: grava a animação da armature no intervalo da cena, uma junta por osso (num rig de controle, só os ossos de deformação), em centímetros e Y para cima, com o JSON ao lado. Ler de volta dá as mesmas juntas nos mesmos lugares.
O BVH guarda só as juntas e os giros: a ponta e a rolagem de cada osso não vão no arquivo, e os ossos da armature importada apontam para a junta filha.
@see retarget character-definition anim-layers motion-check

## Mocap por vídeo (aba Mocap) {#mocap}
@tags mocap captura de movimento video webcam celular drone camera sincronizar calibrar rastrear limpar aplicar rosto corpo dedos maos qr code take tlmocap esqueleto retarget arkit
A aba Mocap tira o movimento do corpo, dos dedos e do rosto de vídeos comuns: arquivos, a webcam do PC e celulares com o Tlender Mobile, um ou vários ao mesmo tempo (mais câmeras, melhor). Um assistente de 6 passos fica na barra do topo; o número de cada passo fica verde quando pronto, azul enquanto roda, amarelo quando um passo anterior mudou e vermelho quando falhou. O padrão faz tudo sozinho: um passo roda na primeira vez em que é aberto, e Fazer tudo roda do começo até a limpeza. Cada passo pode ser refeito sem perder os outros; o ajuste fino fica recolhido.
- 1. Fontes: arraste vídeos para a aba ou use Adicionar vídeos. Webcam abre a câmera do aparelho e Gravar grava; Celulares mostra um QR code: aponte a câmera do celular para ele (o Tlender Mobile abre e vira câmera deste PC pelo Wi-Fi, já no mesmo relógio). Cada fonte é um cartão com miniatura e o papel Corpo, Rosto ou Os dois, sugerido sozinho (rosto grande = Rosto). Na primeira vez as redes de IA são baixadas (Baixar modelos); elas nunca vêm no pacote.
- 2. Sincronizar: as fontes numa linha do tempo, com a forma de onda do som e o movimento da pessoa, alinhadas pelo som, pela luz (um flash) e pelo movimento, com a confiança de cada uma. Arrastar uma fonte corrige à mão; Marcar palma alinha todas no instante do cursor (uma palma, uma claquete).
- 3. Calibrar: com 2 ou mais câmeras paradas, elas são achadas pelo próprio corpo do ator, sem tabuleiro; a vista 3D mostra as câmeras em volta dele. A altura do ator dá a escala (automática: 1,75 m). Com uma câmera só, o chão e a profundidade saem do rastreio.
- 4. Rastrear: o esqueleto sobre cada vídeo e em 3D, os dedos (várias câmeras) e as formas ARKit do rosto. A barra embaixo pinta cada trecho de verde (bom), amarelo (razoável) ou vermelho (ruim), e o motivo aparece ao passar o mouse: oclusão, fora do quadro, desfocado ou escuro, ninguém no quadro, poucas câmeras.
- 5. Limpeza: suaviza sem borrar os golpes, trava os pés no chão e as mãos paradas e não deixa nada atravessar o chão. Para um trecho ruim, arraste na barra com Shift (no toque, só arraste) e use Refazer só este trecho, Ponte sobre o trecho ou Suavizar o trecho. Antes e depois mostra os dois.
- 6. Aplicar: o corpo no esqueleto pronto Mocap Tlender ou num personagem com definição de personagem (retarget), o rosto numa malha com as formas ARKit, numa camada de animação nova. Salvar o take guarda o original (.tlmocap: fontes, sincronia e resultados) para aplicar de novo em outro personagem.
- No Tlender Mobile é a mesma aba, adaptada ao toque: o celular grava, vira câmera de um PC (pelo QR code ou pelo endereço) e roda os mesmos passos.
@see retarget character-definition live-capture anim-layers

## Motion Check {#motion-check}
@tags motion check verificar movimento pe deslizando junta estourando pe atravessando o chao limite violado corrigir camada correcao ir ao quadro opcional
Ferramenta opcional: só aparece com Preferências > Animação > Pose e movimento > Ferramentas de personagem ligado. Desligado, o painel não existe.
O painel Motion Check fica na aba Dados da armature, abaixo de Retarget. Verificar movimento toca o intervalo da cena pela definição de personagem e lista o que parece errado:
- Pé deslizando: um pé no chão que anda ao longo dele (cm/s). Um passo dado baixo, rápido, não conta.
- Junta estourando: uma junta que gira muito num quadro só e volta, ou cujo quaternion troca de sinal (a mesma pose escrita com o sinal oposto, que faz a interpolação dar a volta).
- Pé atravessando o chão: o tornozelo abaixo da altura que tem com o pé no chão (cm).
- Limite da junta violado: uma junta além do limite da Definição de personagem (graus), por exemplo o joelho dobrando para trás.
Clicar num item vai ao pior quadro e seleciona o osso. Corrigir (em cada item) e Corrigir tudo gravam a correção como keys comuns numa camada aditiva chamada Correção, criada quando não existe: o pé que desliza fica preso onde pisou enquanto continua no chão, o pé que atravessa o chão sobe (o corpo sobe junto), a junta que estoura passa a ir do quadro de antes ao de depois sem o salto, e a junta além do limite volta para dentro dele. A animação de baixo não muda; tirar o peso da camada ou apagá-la desfaz as correções.
@see character-definition retarget anim-layers

# AnimGraph {#animgraph}
O AnimGraph monta a animação a partir de clipes e regras, como os grafos de animação dos motores de jogos.

## O que é o AnimGraph {#animgraph-overview}
@tags animgraph grafo estados logica locomocao
Um AnimGraph é um grafo de nodes que calcula a pose de uma armature a cada quadro: toca clipes (actions), mistura, troca de estado conforme parâmetros e aplica IK, olhar para e molas.
- Crie em Propriedades > Objeto > Animação > AnimGraph (+) e ligue "AnimGraph ativo".
- Na timeline o resultado é determinístico: pular para um quadro dá a mesma pose que tocar até ele. Os parâmetros podem ter keyframes.
- Na prévia ao vivo, o grafo roda em tempo real e você muda os parâmetros com controles e teclas.
Desligar o "AnimGraph ativo" volta a armature para o repouso mais as keys dela.
@see animgraph-editor animgraph-nodes

## Editor de AnimGraph {#animgraph-editor}
@tags editor nodes ligar adicionar animgraph
O espaço de trabalho AnimGraph mostra o editor. À esquerda ficam as abas Parâmetros e Detalhes; no centro o grafo.
| Atalho | Ação |
|---|---|
| {key:AGE_ADD} ou clique direito | Adiciona um node (com busca). |
| {key:AGE_DELETE} | Exclui os nodes selecionados. |
| {key:AGE_DUPLICATE} | Duplica. |
| {key:AGE_SELECT_ALL} | Seleciona tudo. |
| {key:AGE_FRAME_ALL} | Enquadra o grafo (ou a máquina de estados). |
| {key:AGE_ENTER} | Entra ou sai da máquina de estados ativa. |
Arraste de uma saída para uma entrada para ligar; ligue a pose final na Pose de saída. Durante a reprodução, cada node mostra o peso e o tempo atuais e as ligações ativas acendem.
@see animgraph-nodes state-machines animgraph-params

## Nodes do AnimGraph {#animgraph-nodes}
@tags clipe blend space mistura aditivo espelho ik olhar mola valor
| Grupo | Nodes |
|---|---|
| Fontes de pose | Tocar clipe, Clipe no tempo, Clipe aleatório, Blend space 1D e 2D (clipes sincronizados pela fase), Animação com keyframes, Pose de repouso. |
| Misturas | Misturar poses, por booleano, por índice, Mistura por ossos (um braço acenando sobre a corrida), Criar aditivo e Aplicar aditivo, Máquina de estados. |
| Procedural | Espelhar pose, Velocidade do tempo, IK de dois ossos, Olhar para, Transformar osso, Mola (jiggle, no espaço do mundo). |
| Valores | Parâmetro, Matemática, Mapear intervalo, Comparar, Lógica, Tempo do grafo, Suavizar valor, Oscilador. |
O painel Detalhes mostra os ajustes do node ativo (clipe, ossos, eixos, velocidade, repetir, espelhar...).
@see state-machines animgraph-params

## Máquinas de estados {#state-machines}
@tags estado transicao condicao crossfade inercializacao qualquer estado
Uma Máquina de estados troca de pose conforme regras. Entre nela com {key:AGE_ENTER} ou duplo clique.
- Cada estado tem um clipe (ou a entrada de mesmo nome do node) e uma velocidade. Um deles é o Estado de entrada.
- Transições ligam estados: condições sobre parâmetros (todas precisam valer), tempo de saída, duração da mistura e se pode ser interrompida.
- Qualquer estado: transições que saem de qualquer estado (pular, morrer...).
- Mistura: crossfade (as duas poses avaliadas) ou inercialização (só o estado novo, e a diferença decai: mais barato e sem pés deslizando).
Durante a reprodução, o estado ativo acende e a transição em andamento mostra o progresso.
@see animgraph-params animgraph-editor

## Parâmetros e prévia ao vivo {#animgraph-params}
@tags parametro float int booleano gatilho tecla ao vivo gravar
Aba Parâmetros: crie parâmetros Decimal, Inteiro, Booleano ou Gatilho e use-os nos nodes (node Parâmetro) e nas condições.
- O valor do parâmetro pode ter keyframes (botão ao lado): o grafo segue a timeline. Um valor animado aparece em verde, e mudá-lo grava um keyframe no quadro atual.
- Ajustes: faixa (mín./máx.) e as teclas + e - para controlar ao vivo.
- O botão de play do cabeçalho liga a prévia ao vivo: o grafo roda em tempo real e as teclas mudam os parâmetros.
- O botão de gravar, com a timeline tocando, transforma os valores ao vivo em keyframes.
@see animgraph-overview state-machines

# Partículas e física {#physics}
Sistemas de partículas, campos de força e colisão.

## Sistemas de partículas {#particles}
@tags particulas particles sistema emissor emitter chuva faiscas poeira explosao fumaca enxame neve fonte predefinicao preset milhoes gpu
Um sistema de partículas emite pontos de uma malha (o emissor), como o sistema de partículas do Blender. Cada sistema é um item Particle System na pilha de modificadores do emissor, e os ajustes ficam em Propriedades > Partículas.
- Adicionar > Partículas cria um emissor já pronto para um efeito: Chuva, Faíscas, Poeira, Explosão, Fumaça (pontos), Enxame, Neve e Fonte. Num objeto que já existe: aba Partículas > + e escolha a Predefinição.
- Emissão: número de partículas, quadros de início e fim, vida e vida aleatória. A partícula n nasce em início + (fim - início) x n / número, sempre no mesmo lugar e na mesma hora: a simulação é determinística.
- Fonte: vértices, faces (pela área, com Distribuição uniforme) ou volume; Jittered espalha por igual, Aleatória sorteia.
- Velocidade: pela normal, pela tangente, alinhada aos eixos do objeto, pela velocidade do emissor e aleatória (m/s).
- Física Newtoniana: massa, tamanho, arrasto, browniano, amortecimento, carga e o integrador (Euler, Ponto médio, RK4, Verlet); Passo de tempo (0,04 s por quadro, como no Blender) e subquadros. Nenhuma: as partículas seguem o emissor. Enxame: regras de separação, alinhamento, coesão, objetivo e predador.
- Rotação: orientação inicial, aleatória, fase e velocidade angular.
- Exibição na viewport: Ponto, Renderizado (o que o render mostra), Círculo, Cruz, Eixos, Esfera (do tamanho da partícula) e Objeto (o objeto ou a coleção do render, mesmo que o render seja outro); cor pelo material, pela velocidade ou pela idade; porcentagem exibida. Os objetos são instanciados na GPU; acima do Limite de triângulos a viewport mostra só uma parte das partículas.
- Render: Esferas (Halo, do tamanho da partícula, com o material do slot escolhido), Objeto (uma cópia do objeto em cada partícula) ou Coleção (um objeto da coleção em cada partícula: em sequência, Escolher aleatoriamente, ou Usar contagem com quantas vezes cada objeto entra; Coleção inteira põe a coleção toda em cada partícula). Rotação do objeto e Escala do objeto mantêm a rotação e a escala do próprio objeto, como no Blender. Desligue Mostrar o emissor para ver só as partículas no render.
- Colisão entre partículas: as partículas se empurram (tópico abaixo).
- Simular na GPU (ligado): a viewport simula e desenha milhões de partículas na placa de vídeo, sem passar pela CPU. O enxame e a expressão rodam na CPU.
| Física | O que é |
|---|---|
| Newtoniana | Gravidade da cena, campos de força, arrasto e colisões. |
| Nenhuma | Ficam presas ao emissor. |
| Enxame | Voam em bando (boids), evitando colisões. |
> Os números batem com os do Blender 5.1 nas mesmas condições (gravidade, integradores, campos, quiques).
@see particle-modules force-fields particle-cache collision

## Módulos e expressão {#particle-modules}
@tags modulos niagara turbulencia curl noise vortice atrator vento arrasto limite velocidade chao caixa matar tamanho cor vida expressao wrangle houdini
Os módulos são forças e regras só deste sistema, em ordem, como os módulos do Niagara: Propriedades > Partículas > Módulos > Adicionar módulo. Posições ficam no espaço do emissor.
| Módulo | O que faz |
|---|---|
| Turbulência | Ruído curl (redemoinhos sem fontes nem sumidouros): força, escala, velocidade e oitavas. |
| Vórtice | Gira em volta de um eixo e puxa para ele. |
| Atrator | Puxa para um ponto, com raio. |
| Vento | Arrasta para a velocidade do vento, com rajadas. |
| Arrasto | Freia (linear e quadrático). |
| Limitar velocidade | Máxima e mínima. |
| Chão | Um plano em Z que quica, com atrito, ou mata. |
| Caixa que mata | Mata dentro ou fora de uma caixa. |
| Tamanho / Cor ao longo da vida | Do nascimento à morte, em todo modo de exibição e no render: esferas e objetos instanciados sem material ficam com a cor do módulo; num material, Informações da partícula > Cor ou Informações do objeto > Cor a leem. |
| Expressão | Liga o painel Expressão. |
- Expressão: uma linha por atribuição, como o POP Wrangle do Houdini: `vz = vz + 2 * sin(t)`. Escreve px py pz vx vy vz size e lê também age, life, id, t e rand. Roda na CPU, depois de cada passo.
@see particles

## Campos de força {#force-fields}
@tags campo de forca force field vento wind vortice vortex magnetico harmonico carga lennard jones turbulencia arrasto drag queda falloff gravidade
Adicionar > Campo de força cria um empty com um campo, como no Blender; em qualquer objeto, Propriedades > Física > Campo de força.
| Tipo | O que faz |
|---|---|
| Força | Empurra (força positiva) ou puxa (negativa) a partir do centro; com 1/r² como a gravitação. |
| Vento | Sopra ao longo do Z do objeto, a partir do plano dele. |
| Vórtice | Gira em volta do Z do objeto. |
| Magnético | Desvia as partículas em movimento. |
| Harmônico | Uma mola até o centro, com amortecimento e comprimento em repouso. |
| Carga | Atrai ou repele pela carga das partículas. |
| Lennard-Jones | Repulsão de perto, atração de longe. |
| Turbulência | Ruído com tamanho. |
| Arrasto | Freia, linear e quadrático. |
- Queda: Esfera, Tubo ou Cone, potência, distâncias mínima e máxima, direção Z (os dois lados, só +Z ou só -Z), ruído e fluxo.
- Os pesos de cada tipo ficam no sistema: Partículas > Pesos dos campos (a gravidade também).
- A gravidade da cena (-9,81 m/s² em Z) fica em Física > Gravidade da cena.
@see collision particles

## Colisão {#collision}
@tags colisao collision quicar quique amortecimento atrito permeabilidade aderencia matar colisor
Uma malha com o modificador Collision (Propriedades > Física > Colisão) faz as partículas quicarem nela.
- Amortecimento (0: quique perfeito), atrito, as versões aleatórias, permeabilidade (chance de atravessar), aderência e Mata as partículas.
- No sistema: Integração e colisão > Colidir com os objetos de colisão, Colidir pelo tamanho (o raio é o tamanho da partícula) e Morrer ao colidir.
- A malha conta como está no quadro (deformada, animada).
@see force-fields particles particle-collision

## Colisão entre partículas {#particle-collision}
@tags colisao entre particulas self collision empilhar pilha esfera raio forma objeto elasticidade atrito grudar dem pbd
Com Propriedades > Partículas > Colisão entre partículas ligado, as partículas do sistema se empurram umas às outras e se empilham. É um solver de contatos por posição (como o FleX e os contatos do Houdini) numa grade que é refeita a cada subpasso, igual na CPU e na GPU e determinístico.
- Forma Esfera: o raio é o tamanho da partícula vezes um fator, ou um Raio personalizado.
- Forma do objeto: a partícula colide pela forma do objeto instanciado (ou de um Objeto da forma escolhido; numa coleção, cada partícula pela do seu objeto). A forma vira um conjunto de esferas (Esferas por forma, até 64): mais esferas acompanham melhor a superfície e custam mais. O painel mostra o erro médio das formas. Com Rotação ligada, as partículas giram com os contatos.
- Elasticidade (0: param, 1: quicam inteiro), Atrito, Amortecimento, Grudar (as partículas ficam juntas) e Iterações (mais = pilhas mais firmes).
- Colidir com os sistemas: os sistemas que vêm antes na lista viram obstáculos deste (eles não sentem este). Com eles a simulação fica na CPU.
- Funciona com os colisores de malha, o cache e o bake, na CPU e na GPU.
@see particles collision particle-cache

## Cache e bake {#particle-cache}
@tags cache bake memoria disco quadros pular determinismo checkpoint
O estado de cada quadro fica guardado: voltar na timeline não simula de novo. Com muitas partículas, a memória (Cache > Memória) guarda um quadro a cada tanto e os do meio são simulados de novo a partir do anterior: o resultado é idêntico.
- Mudar um ajuste, o emissor, um campo ou um colisor limpa o cache: o próximo quadro mostrado simula de novo.
- Bake congela o sistema: todos os quadros do intervalo do cache, na memória ou numa pasta (Cache em disco: ao lado do arquivo .tlend, em <arquivo>_particles). Liberar bake volta a simular.
- Na GPU, o estado e os pontos de volta ficam na placa; o render (F12) lê o quadro da GPU.
@see particles

## Líquidos {#liquids}
@tags liquido agua fluido flip apic mantaflow liquigen dominio emissor colisor whitewater espuma spray bolhas viscosidade mel lava tensao superficial represa
Água e outros líquidos simulados em tempo real (FLIP/APIC na GPU, ou na CPU), como o Fluid do Blender do tipo Líquido. Uma malha vira **Domínio** (a caixa onde o líquido vive; a malha dele passa a ser a superfície do líquido em cada quadro), **Fluxo** (de onde o líquido sai ou por onde ele vai embora) ou **Efetor** (um obstáculo, que pode se mover ou ser uma personagem com armature).
- Física > Líquido liga numa malha: a primeira da cena vira Domínio, as seguintes Fluxos; o tipo muda no painel.
- Adicionar > Simulação > Líquidos tem cenas prontas (represa rompendo, gota, respingo, cachoeira, fonte, mel, lava, mercúrio, pasta de dente, gosma, piscina com cáusticas, rastro de barco, jatos cruzados, splat na parede, encher o cubo, ondas). Objeto > Efeitos rápidos > Líquido rápido transforma as malhas selecionadas em água dentro de um domínio.
- Toque a timeline (Espaço): cada quadro simula e fica no cache; voltar mostra do cache, pular para frente simula os quadros do meio. Mudar um ajuste deixa o cache desatualizado até simular de novo. Bake guarda todos os quadros (memória ou disco).
- O bake em disco grava cada quadro assim que ele é simulado (numa thread, enquanto os quadros seguintes simulam), sem guardar o bake inteiro na memória até o fim; na GPU, o começo de cada subpasso e o primeiro lote do gradiente conjugado vão num só envio (menos esperas numa GPU ocupada).
- Fluxo: Geometria enche uma vez no quadro inicial, Entrada emite a cada passo (com velocidade inicial, pela normal ou o movimento do objeto), Saída drena. Efetor: Inverter faz dele um recipiente; Plano para objetos finos; Flutua para um corpo rígido ativo (o empuxo volta para ele).
- Tipo de líquido (Água, Óleo, Mel, Gosma, Lava, Pasta de dente, Mercúrio) ajusta viscosidade, tensão superficial e FLIP/APIC de uma vez.
- Whitewater: spray, espuma e bolhas nascem onde o ar fica preso, nas cristas das ondas e onde há energia; aparecem como pontos brancos na vista e saem no PLY.
- Exibição mostra a malha, as partículas (cor pela velocidade, viscosidade ou idade) ou as duas.
- Exportar e importar: partículas e whitewater em PLY (posição, velocidade e tipo), a superfície como OpenVDB (nível + velocidade), sequências do intervalo do cache; a malha de cada quadro sai em Arquivo > Exportar > Alembic. Importar partículas (PLY) põe os pontos como o líquido do quadro inicial; Importar VDB como malha faz uma malha de um nível ou densidade.
- Mover o domínio, um fluxo ou um efetor (G/R/S ou o manipulador) não simula no meio do arraste: o quadro atual vai junto com o domínio. Ao soltar, o líquido é simulado de novo em fatias entre os quadros da interface (a tarefa Simulando aparece no canto), sem travar. Depois do bake o líquido fica preso ao domínio: mover ou girar o domínio leva o bake junto, sem simular.
- Efetor > Adesão: o líquido perto do objeto gruda nele, acompanha o movimento e escorre devagar. O objeto ganha o atributo "wetness" (1 onde a água toca, secando em Tempo para secar), que o material lê pelo node Atributo; cada quadro do cache guarda o seu.
- Com um objeto selecionado, Adicionar > Simulação > Líquidos monta a cena no lugar dele (a base do domínio na base do objeto).
> A resolução é o número de células no lado maior do domínio. 64 é rápido para testar; 128 a 256 dá respingos finos (milhões de partículas na GPU).
@see physics collision force-fields particle-cache
## Fluidos em voxels {#voxel-fluids}
@tags voxel voxels blocos minecraft água lava gás fumaça vapor fonte infinita níveis massa autômato celular cubos
Líquidos e gases simulados bloco a bloco, como no Minecraft. Uma malha vira o **Domínio** (a caixa de blocos; a malha dele vira os blocos de cada quadro, desenhados como a água do Minecraft: topo inclinado, as faces entre blocos do mesmo fluido escondidas), uma **Fonte** (faz ou tira fluido onde está) ou um **Obstáculo** (blocos sólidos).
- Física > Voxels liga numa malha: a primeira da cena vira o Domínio, as seguintes Fontes; troque o tipo no painel.
- Adicionar > Simulação > Voxels tem cenas prontas (cascata de blocos, lago enchendo, lava em blocos, fumaça em blocos, gás pesado, fonte termal, água infinita). Objeto > Efeitos rápidos > Líquido/Gás em voxels rápido transforma as malhas selecionadas em fontes dentro de um domínio.
- Mundo de blocos: Tamanho do bloco em metros (Blocos no máximo limita o lado maior). Com **Toda malha é sólida**, toda malha visível dentro do domínio vira blocos sólidos (o centro do bloco dentro dela; partes mais finas que um bloco, como planos e paredes finas, também seguram o fluido). Paredes: os lados abertos deixam o fluido sair (o gás sai pelo topo).
- Líquido, regra **Níveis (Minecraft)**: a fonte nunca acaba; cada bloco que escorre perde um nível por bloco (Alcance: água 7, lava 3), cai reto e só se espalha para os lados sobre algo sólido, indo para a descida mais perto (Procura de descidas: água 4, lava 2). Fontes infinitas: um bloco entre duas fontes, sobre o chão, vira fonte. Tirar a fonte faz a água secar.
- Líquido, regra **Massa**: cada bloco guarda uma quantidade que cai, se nivela com os vizinhos e sobe quando está apertada: o volume se mantém e uma bacia enche por igual.
- Gás: densidade por bloco que sobe (Empuxo positivo: fumaça, vapor) ou desce (negativo: gás pesado), se espalha e some (Dissipação por segundo). Sólidos e líquido seguram o gás; o líquido que entra num bloco empurra o gás para cima.
- Atualizações por segundo: o ritmo do líquido e do gás (a água do Minecraft: 4; lava 2/3). Cada atualização é inteira e determinística: o mesmo resultado em qualquer máquina.
- Fonte: Faz líquido ou gás; Sempre (blocos-fonte que nunca acabam onde o objeto está, mesmo animado), Encher uma vez (no quadro inicial: com Níveis, um lago de fontes) ou Dreno (esvazia os blocos).
- Materiais: o 1º do domínio é o do líquido, o 2º o do gás. O atributo "density" (node Atributo) tem a altura do líquido e a densidade do gás: as predefinições ligam o alfa do gás nele.
- Toque a linha do tempo (Espaço): cada quadro simula e fica no cache (exato); voltar mostra o cache, pular simula os quadros do meio, mudar um ajuste desatualiza. Bake congela todos os quadros.
> Blocos de 0,25 m num domínio de alguns metros simulam na hora; 64³ blocos tocam a ~10 ms por quadro.
@see liquids smoke physics
## Corpos rígidos {#rigid-bodies}
@tags corpo rigido rigid body fisica cair pilha domino quicar atrito massa densidade passivo ativo animado colisao forma mundo cache bake
Objetos que caem, quicam, empilham e se empurram. Objeto > Corpo rígido > Adicionar ativo (ou Propriedades > Física > Corpo rígido) e um chão com Adicionar passivo; aperte Espaço. Os ajustes e os números são os do Blender (Rigid Body World e o painel Rigid Body), num solver próprio feito para muitos corpos.
- Tipo: Ativo (a simulação move) ou Passivo (parado, ou Animado: segue a própria animação ou a armature e empurra os ativos). Dinâmico desligado deixa um ativo parado até ser ligado na animação.
- Forma: Caixa, Esfera, Cápsula, Cilindro, Cone, Casco convexo, Malha (para passivos com formas côncavas; Deformando segue a malha deformada) e Composto (os filhos com corpo rígido, ou a malha em peças convexas).
- Atrito e Ricochete (combinados por multiplicação, como no Bullet), Margem, Coleções de colisão (só colidem corpos com uma coleção em comum), Desativação e Amortecimento.
- Calcular massa: a massa pelo volume da forma e uma densidade da tabela do Blender (Concreto, Aço, Madeira...).
- Mundo de corpos rígidos (no painel): Subpassos por quadro (10, como o Blender), Iterações, Velocidade, intervalo de quadros, Dormir em repouso (parados não custam nada), Inércia com a escala, memória do cache e as sobreposições Mostrar formas de colisão e Mostrar contatos.
- Cada quadro tocado fica no cache: voltar na timeline não simula de novo e pular para a frente simula os quadros do meio. Bake grava todos os quadros (na memória ou numa pasta, com Bake no disco); Bake para keyframes (Objeto > Corpo rígido) troca a simulação por keys.
- Aplicar transformação deixa os objetos onde a simulação os pôs.
- Adicionar > Simulação > Corpos rígidos tem cenas prontas: Dominós, Pilha de caixas, Esferas caindo, Demolição, Corrente pendurada e Corrente. Objeto > Efeitos rápidos > Cair com física faz os selecionados caírem num chão.
@see rigid-constraints collision

## Restrições de corpos rígidos e correntes {#rigid-constraints}
@tags restricao rigid body constraint junta dobradica hinge pino point slider piston mola spring motor quebrar break cola corrente chain elo
Uma restrição prende dois corpos rígidos: Propriedades > Física > Restrição de corpo rígido num vazio (ou Objeto > Corpo rígido > Conectar com os corpos selecionados, que cria os vazios).
- Tipos do Blender: Fixa, Ponto, Dobradiça (gira em Z), Deslizante (anda em X), Pistão, Genérica (limites por eixo), Genérica com mola (molas por eixo, Blender 2.7 ou 2.8) e Motor (velocidade alvo linear e angular com impulso máximo).
- Limites em metros e graus no espaço do vazio; Desativar colisões entre os dois corpos.
- Quebrável: a restrição se solta quando o impulso passa do Limiar. Efeitos rápidos > Colar com quebra prende os selecionados assim.
- Conectar: Selecionados ao ativo, ou Corrente pela distância (cada corpo ao mais próximo).
- Corrente (Objeto > Corpo rígido > Corrente): elos do cursor para baixo, entre dois objetos selecionados (presa a eles se tiverem corpo rígido, cortada nas superfícies deles) ou ao longo de uma curva selecionada. Cada elo fica a 90° do vizinho, com a ponta dentro do furo dele: a junta de elo deixa a ponta correr no furo, limita a torção e a inclinação e tem o atrito do metal, então a corrente não gira sozinha, não se solta e não se atravessa; os elos pesam como aço pelo tamanho e pela espessura.
@see rigid-bodies
## Terreno deformável {#deformable-terrain}
@tags terreno areia terra lama neve cascalho granular mpm rastro pegada sulco afundar criatura heightfield deformavel
Com Propriedades > Física > Terreno deformável (ou Adicionar > Simulação > Terreno), uma malha vira um terreno de areia, areia molhada, terra, lama, neve ou cascalho que afunda, escorre e guarda as marcas do que o toca: objetos com Colisão, corpos rígidos e personagens deformados por uma armature.
- O terreno continua um heightfield (uma altura por coluna sobre a malha, que é deformada por ela). Onde algo toca, a camada de cima (Profundidade ativa) acorda em partículas (MLS-MPM na GPU, ou na CPU), em blocos de 8×8 colunas; quando o que acordou para de mexer, volta para o heightfield. A massa se conserva: os grãos viram altura onde caíram.
- Materiais: areia (Drucker-Prager), terra e areia molhada (com coesão), lama (viscoplástica, escorre devagar e guarda sulcos), neve (compacta e se parte) e cascalho. Atrito, Coesão e Umidade mudam o comportamento; Tamanho do grão é a resolução (grãos menores = mais partículas).
- Modo Rastros (leve): sem partículas; o que pressiona afunda o terreno até o fundo dele, parte do volume vai para a borda (Compactação), o resto compacta, e a Elasticidade devolve parte quando solta. Bom para pegadas e rodas em cenas grandes.
- Exibição: os grãos soltos aparecem sobre o terreno (Soltos, Todos ou Nenhum); no render (F12) eles são esferas com o material do terreno.
- O material do terreno lê a imagem de atributos "granular:<objeto>:attrs" (R perturbação, G profundidade do rastro, B idade, A umidade) por um node Textura de imagem em Não-cor; a predefinição já monta cor revolvida, umidade e relevo com ela.
- Simula enquanto a timeline anda e guarda os quadros no cache (Cache > Memória); um pulo simula os quadros do meio. Bake grava todos os quadros (na memória, ou ao lado do .tlend em <arquivo>_granular).
- Corpos rígidos dinâmicos que caem ou se apoiam no terreno recebem o empurrão da areia de volta (mão dupla): o peso da areia sobre eles e o apoio dela sob eles.
- Criatura saindo da terra: a predefinição monta um terreno e uma criatura com esqueleto que sobe de dentro dele.
- Adesão: lama (0,7), terra molhada e neve grudam nos objetos que entram e saem delas, ficam na superfície deles e caem aos poucos; areia seca e cascalho não grudam.
- Mover o terreno ou um colisor não simula no meio do arraste; ao soltar, o terreno é refeito e simulado em fatias, sem travar. Um terreno com bake leva o bake junto quando é movido. Com um objeto selecionado, Adicionar > Simulação > Terreno faz o terreno sob ele (maior que o objeto).
- Respingos: o que cai rápido no terreno joga material para cima e para os lados (Respingos, a partir da Velocidade mínima do respingo); no modo Rastros são pedaços que voam e caem de volta, somando-se ao chão onde caem (a massa se conserva); no modo Partículas os grãos ao lado do impacto são lançados pela própria simulação.
- Limite de picos: a superfície do terreno não sobe mais que isso acima da vizinhança. O material que sobe preso a um objeto que sai da terra (lama grudada numa criatura) ou que voa aparece como grãos soltos e montes por cima, sem esticar a malha do terreno numa coluna; quando cai, volta a ser chão.
@see collision particle-cache
## Queimar e camada molhada {#burn-wet}
@tags queimar fogo chama brasa carvão carbonizar papel consumir cinza molhado umidade agua secar camada material chuva
Propriedades > Física > Queimar (ou Objeto > Efeitos rápidos > Queimar / Queimar como papel, ou Adicionar > Simulação > Queimar e molhar) põe o modificador Burn numa malha: uma frente de fogo percorre a superfície a partir de onde ele começa.
- Ignição: perto de um objeto (um empty, uma tocha: acende tudo a menos do Raio por onde passa), um grupo de vértices (peso acima de metade acende no início), as chamas das simulações de fogo (o que a chama toca acende, acima do Limiar da chama) e as brasas de outros objetos que queimam (a menos da Distância para pegar fogo: o fogo passa de um objeto para o outro).
- A frente anda na Velocidade (m/s), mais rápido para cima (Subida), com um Ruído que a deixa irregular; cada ponto queima pelo Combustível (segundos; o Grupo do combustível dá a quantidade por vértice, 0 não queima). O que está molhado (o atributo de umidade dos líquidos ou a camada molhada) queima devagar ou não queima (Resistência da umidade).
- Carbonizar: escurece num anel chamuscado antes da frente, a brasa brilha branca e laranja na frente (Largura da brasa, Temperatura da brasa: corpo negro) e o que queimou fica preto mantendo a forma. Consumir como papel: um anel escurece, a borda incandescente come o objeto (Atraso para consumir), a borda Enrola para cima e as faces consumidas saem da malha até não sobrar nada.
- Aparência: com Camada queimada nos materiais, o node Queimado é posto por cima de todos os materiais do objeto (cores do carvão e do chamuscado, intensidade da brasa, ruído da borda); no render, na viewport renderizada e no Tempo real. Os atributos "char", "ember", "burn" e "temperature" ficam na malha para os seus próprios materiais (node Informações de queima).
- Fogo e fumaça: com Alimentar o fogo, a frente emite combustível, calor e chama nos domínios de fumaça da cena; Domínio de fogo em volta cria um. As predefinições Papel queimando e Tronco carbonizando já trazem o domínio.
- O estado é um tempo de ignição por vértice: voltar na linha do tempo mostra os quadros de antes sem refazer nada; mudar os ajustes recomeça.
- Camada molhada (Propriedades > Física > Camada molhada, ou Objeto > Efeitos rápidos > Camada molhada / Encharcar): onde a superfície está molhada (o Atributo, "wetness" dos líquidos), um Material molhado escolhido por você é misturado por cima dos materiais, ou a película de água: escurece (Escurecer), brilha (Rugosidade) e pode ter Tonalidade (água barrenta). Seca no Tempo para secar depois que a água sai; Molhado em tudo deixa o objeto inteiro molhado. Borda e Ruído quebram a borda da mancha.
- Nodes: Camada molhada (um shader por cima de outro pela umidade), Queimado (o shader com carvão, brasa e a parte consumida) e Informações de queima (os atributos).
@see liquids smoke deformable-terrain
## Destruição {#destruction}
@tags destruicao fratura voronoi cell fracture quebrar peças cola dano cluster vidro madeira concreto pedra metal tijolos detritos explodir dinamica
Propriedades > Física > Fratura quebra uma malha em peças de Voronoi (como o Cell Fracture do Blender, só que centenas de vezes mais rápido) e cola as peças com restrições que quebram por impulso. As peças viram objetos com corpo rígido numa coleção própria; o objeto inteiro fica oculto.
- Material: Pedra / concreto (ruído nas faces e arestas internas), Vidro (estilhaços radiais e anéis em volta do impacto), Madeira (lascas ao longo da Fibra), Metal (poucos pedaços e um amassado no impacto) e Simples (células planas).
- Pontos: Volume (dentro da malha), Caixa delimitadora, Vértices ou Impacto (concentrados no ponto de impacto). Peças, Semente, Ruído dos pontos e Margem (a folga entre as peças). Recursão quebra de novo as maiores (ou as menores, ou perto do impacto).
- As faces internas usam o slot Interior com um material próprio (pedra, vidro, madeira ou metal) e UVs planas. Malhas abertas são fechadas antes; uma folha (um plano) ganha espessura.
- Quebrar aqui: clique num ponto da superfície e o objeto fratura a partir dele (o impacto fica ali).
- Cola e conexões: Resistência (impulso por m² de contato), Clusters (pedaços grandes que se soltam primeiro; dentro deles a cola é Força do cluster vezes mais forte), Dano que se propaga e Dano do impacto (a cola em volta de uma quebra enfraquece), Dormir até o impacto (as peças só ficam dinâmicas quando algo as toca), Âncora na base (as peças de baixo ficam passivas), Fratura dinâmica (o objeto fica inteiro até um impacto acima do Impulso que quebra; então as peças entram no lugar dele com a mesma velocidade) e Detritos (lascas lançadas a cada quebra).
- A simulação anda com a timeline, guarda cada quadro no cache e um pulo simula os quadros do meio. Os eventos de quebra ficam públicos para a fumaça e as partículas.
- Adicionar > Simulação > Destruição: Parede de tijolos, Parede de concreto, Vidro, Tronco de madeira, Placa de metal, e com uma bola na corrente que já bate: Parede e bola de demolição, Vidraça e bola (em Vegetação: Árvore e bola de demolição). Objeto > Efeitos rápidos: Fraturar, Explodir, Estilhaçar, Lascar.
@see foliage particle-cache

## Vegetação {#foliage}
@tags vegetacao arvore arbusto grama planta vento galho folha balancar quebrar rajada colisao floresta
Adicionar > Simulação > Vegetação cria árvores, arbustos e grama que balançam ao vento. Uma malha qualquer vira planta em Propriedades > Física > Vegetação (o esqueleto é detectado pela forma: faixas de altura a partir da parte de baixo).
- Cada galho é uma haste com mola de flexão da madeira (Elasticidade e Rigidez: tronco firme, pontas moles), a inércia do que está acima dela e Amortecimento. As folhas são cartões que tremulam (Tremulação das folhas).
- O vento vem dos campos de força da cena (Vento, Turbulência...), com Rajadas. Os colisores empurram os galhos (um personagem passando pelo arbusto).
- Galhos quebram: um galho cujo momento fletor passa da Resistência da madeira se solta e cai. Folhas se soltam com o vento forte (Força que solta a folha) e caem flutuando. Destruir solta todos os galhos de uma vez; Impacto que destrói faz isso quando um corpo rígido bate na planta, e Tronco destrutível quando a fratura dinâmica desse objeto quebra.
- Gerador: Altura, Raio, Níveis, Galhos, Ângulo, Comprimento, Afinamento, Folhas por galho, Tamanho da folha, Tortuosidade e Semente (a mesma semente dá a mesma planta).
- Para bosques, cada planta é simulada em paralelo; Distância do LOD simula as plantas longe da câmera com menos detalhe.
@see destruction force-fields
## Campos de grama {#grass-field}
@tags grama grass campo gramado capim lamina blade gpu vento rajada pisar dobrar lod densidade milhoes area grande sombra
Adicionar > Simulação > Vegetação > Grama (10 x 10 m) ou Campo de grama (100 x 100 m com morros) cria um chão com o modificador Campo de grama; Gramado, Grama alta e Grama seca são outros visuais. Objeto > Efeitos rápidos > Grama nos selecionados cobre qualquer malha, e Propriedades > Física > Campo de grama liga ou desliga numa malha.
- As lâminas são feitas e animadas na GPU a cada quadro: milhões delas em áreas grandes. Perto, todas e com 5 segmentos; mais longe, uma parte delas (Distância do detalhe e Queda do detalhe), mais largas para cobrir o chão e com menos segmentos; só os blocos que a câmera vê são desenhados, até o Máximo na vista.
- Densidade (lâminas por m²), Altura, Largura, Inclinação e as variações; Tufos agrupa a densidade em manchas. Densidade por máscara: um Grupo de vértices ou o canal vermelho de uma Imagem pelas UVs (Inverter).
- Cor: da raiz à ponta, Variação da cor por lâmina e Manchas secas na Cor seca.
- Vento: a Brisa do próprio campo (velocidade e Direção) mais os campos de força da cena (Vento, Vórtice, Turbulência...) pela Resposta aos campos, com Rajadas que andam com o vento e o Balanço de cada lâmina.
- Interação: objetos que passam pela grama a empurram e deitam (Todos os objetos ou Só colisores); ela se levanta em Tempo para levantar.
- Sombras na vista: as lâminas lançam e recebem a sombra do Sólido. No render (F12, vista Renderizada) as lâminas que a câmera vê viram triângulos com o mesmo nível de detalhe (Detalhe no render), até o Orçamento do render; cada lâmina é um fio de hair (Informações do hair: Interceptação, Aleatório, Cor da superfície = a cor da lâmina). Material do render: vazio usa as cores dos ajustes.
@see foliage force-fields
## Fogo, fumaça e explosões {#smoke}
@tags fogo fumaca explosao fire smoke explosion embergen dominio emissor colisor combustivel chama vortice turbulencia gpu
Um objeto Volume que simula é o domínio: a fumaça só existe dentro da caixa dele. Qualquer malha, empty ou curva pode emitir (Propriedades > Física > Emissor de fumaça) ou bloquear o gás (Colisor de fumaça). A simulação roda na GPU quando há uma (igual à da CPU) e avança com a timeline: cada quadro tocado fica no cache, pular para a frente simula os quadros do meio.
- Adicionar > Simulação > Fogo e fumaça: as predefinições (vela, tocha, jato de fogo, chama de fogão, fogueira, fogo no chão, incêndio de óleo, fogo de jogo, fogo mágico, explosões aérea, de artilharia, de jogo, mágica e de gás, disparo, gelo seco, chaminé, fumaça leve, vapor, poeira de impacto, erupção vulcânica, nebulosa), criadas no cursor 3D com o domínio, o emissor e o material.
- Objeto > Efeitos rápidos > Fumaça rápida, Fogo rápido, Explosão rápida: os objetos selecionados viram emissores e o domínio é criado em volta deles.
- O painel Fogo e fumaça do domínio tem os quatro controles do EmberGen (Detalhe, Combustão, Turbulência, Dissipação), a cor do fogo e a da fumaça; os painéis seguintes têm todos os ajustes: voxel, domínio adaptativo (a grade segue a fumaça), paredes fechadas, combustão (ignição, queima, calor, chama, fumaça, expansão do gás), flutuação, resfriamento e dissipação, vorticidade e ruído.
- O emissor: forma (a malha, uma primitiva exata, as partículas do objeto ou a curva), o que ele solta (densidade, temperatura, combustível, chama), a velocidade (pela normal, do movimento, inicial), ruído e quando (quadros e rajadas). Combustível acima da temperatura de ignição queima e vira chama, calor, fumaça e expansão (as explosões).
- Cache: o intervalo de quadros e a memória. Bake grava um OpenVDB por quadro (densidade, temperatura, combustível, chama; 16 bits por padrão) ao lado do arquivo, e a cena passa a ler de lá até Liberar bake. Exportar o quadro em VDB grava só o quadro atual.
- Cenas pesadas (uma casa pegando fogo, com paredes, portas e janelas): as paredes paradas são voxelizadas uma vez e juntadas num colisor só, a caixa adaptativa cresce com folga (realoca poucas vezes, reaproveitando a memória da GPU) e o bake grava os VDB em várias threads enquanto a GPU simula os quadros seguintes. A casa de teste (4,8 milhões de células, 250 quadros) faz o bake em ~30 s numa RTX 3060.
- Os nodes de volume Fogo, Fumaça e Explosão (Shader Editor > Adicionar > Shader) dão o visual pronto: a densidade, a cor da fumaça, a chama em corpo negro (ou azul, verde, roxo) e o brilho da fumaça quente. A chama vai do vermelho na borda ao laranja e amarelo no meio (1300 K a 2800 K no Fogo). A fumaça das chamas tem três opções: Sombra da fumaça (o quanto ela escurece e faz sombra), Luz própria da fumaça (para ela aparecer numa cena escura) e Fumaça do calor (o ar quente acima das chamas vira fumaça mesmo onde a simulação fez pouca). Informações do volume lê as grades.
- Mover um emissor ou o domínio não simula no meio do arraste: o quadro atual fica (preso ao domínio) e, ao soltar, a fumaça é simulada de novo em fatias entre os quadros da interface. O bake fica no espaço do domínio: movê-lo leva o bake junto. Com um objeto selecionado, Adicionar > Simulação > Fogo e fumaça monta o efeito no lugar dele.
@see volume-objects force-fields particles

## Objetos Volume e OpenVDB {#volume-objects}
@tags volume vdb openvdb grade grid sequencia embergen importar exportar densidade flipbook sixway jogos
Um objeto Volume mostra um arquivo OpenVDB (.vdb, ou uma sequência: um arquivo por quadro, como o EmberGen e o Blender gravam) ou o resultado de uma simulação de fumaça. Na aba Física, Arquivo OpenVDB escolhe o arquivo; Sequência, quadro inicial, deslocamento e modo (cortar, estender, repetir, vai e volta) seguem as regras do Blender.
- As grades são lidas pelo nome (density, temperature, flame ou flames, fuel); qualquer outra fica disponível para o node Atributo (pelo nome) no render.
- Na vista 3D o volume é desenhado em tempo real (sombra própria, a luz da cena, os objetos dentro dele o cortam); no Renderizado e no F12 o path tracer amostra as grades esparsas (igual na CPU e na GPU).
- O material do volume usa os nodes de volume: Principled Volume multiplica a densidade e a temperatura pelas grades, como o Cycles.
- NanoVDB: Arquivo > Exportar > OpenVDB com a variante "NanoVDB (.nvdb)" grava cada quadro no formato plano que os renderizadores de GPU leem, com as grades de float e de vetor. Os arquivos do OpenVDB 13 (o da Blender 5.3) são lidos como os anteriores.
- Flipbooks para jogos: a variante "Flipbook EXR (vetores e six-way)" grava, por objeto, o atlas dos quadros vistos de frente (<nome>.exr, cor linear sem pré-multiplicar e alfa), os vetores de movimento (<nome>_mv.exr: a velocidade do gás vista de frente, em tiles por quadro, x para a direita e y para cima, espalhada um pouco além da fumaça), as duas texturas six-way da Unity (<nome>_6way_a.exr: R direita, G cima, B trás, A alfa; <nome>_6way_b.exr: R esquerda, G baixo, B frente, A emissão) e um <nome>.json com a grade, os quadros e o fps. Uma engine mistura dois quadros movendo cada um pelos vetores, em vez de só cruzar um com o outro. Os vetores de uma simulação vêm do solver: ela é simulada de novo do começo para isso; um bake ou um arquivo sem a grade velocity sai sem vetores (o relatório avisa). A variante "Flipbook (atlas PNG)" continua igual.
- Importar flipbooks: Arquivo > Importar > OpenVDB também abre um flipbook (o .json, ou um atlas .exr/.png cujo nome diga a grade, como fumaca_8x8.png). Os quadros viram uma sequência de imagens numa pasta <nome>_quadros ao lado e entram num plano de pé virado para -Y, com um material que mostra a cor como emissão e usa o alfa; o plano toca um tile por quadro da cena, em loop, desde o início da cena.
@see smoke

## Nodes de simulação e a aba Simulation {#simulation-nodes}
@tags simulation simulacao nodes embergen liquigen gas fogo fumaca liquido agua terreno areia lama particulas emissor forca colisor template
A aba Simulation monta as simulações com nodes, como o EmberGen e o LiquiGen: a vista 3D (Prévia do material), os Nodes de simulação, a linha do tempo com o cache e as Propriedades. A árvore não é um solver novo: ela cria e mantém os objetos que as simulações já usam (o domínio Volume do gás, a caixa do líquido, o plano do terreno, os emissores, os vazios dos campos de força e os materiais).
- Comece por um template (cabeçalho > Templates, ou os botões Fogo, Líquido, Terreno e Partículas da árvore vazia): as predefinições de Fogo e fumaça, Líquidos e Terreno viram árvores com os mesmos objetos e ajustes; Importar da cena faz os nodes das simulações que a cena já tem.
- O fluxo: Formas (Forma primitiva, Objeto, Partículas) entram nos Emissores (Emissor de gás, Emissor de líquido, Dreno, Emissor de partículas), que entram numa Simulação (gás, líquido, terreno deformável, partículas); Forças, Colisores e Modificadores (Combustão, Dissipação, Turbulência, Whitewater, Superfície do líquido) entram nela também; a Simulação sai para o Material e o Exportar.
- Cada tipo de ligação tem uma cor e só liga no tipo certo (um emissor de líquido não entra no gás); as entradas Formas, Emissores, Forças, Colisores e Modificadores aceitam várias ligações (o socket alongado).
- Os nodes guardam o "quê" (os ajustes) e os objetos o "onde": mova, gire e escale as formas, o domínio e os campos na vista 3D. Clicar num node seleciona o seu objeto, e selecionar o objeto ativa o node. Apagar um node que criou um objeto apaga o objeto.
- Prévia ao vivo: mudar um valor muda o objeto na hora; o cache fica para trás e a simulação é refeita em segundo plano, quadro a quadro, como na aba Física. Um ajuste mudado nas Propriedades volta para o node; o que nenhum node mostra fica como as Propriedades o têm.
- O node da simulação mostra o estado (elementos, quadros no cache, memória, GPU) e tem Bake, Liberar, Limpar e Física (seleciona o domínio para a aba Física). Bake de tudo, no cabeçalho, faz todas as simulações da cena.
- Material: escolhe o material do domínio (o gás ou a superfície do líquido); Novo cria um pronto (fogo, água, areia) e Editar abre o Editor de shader nele, onde os nodes Fogo, Fumaça, Explosão, Água e os demais dão o visual.
- Exportar: grava cada quadro do intervalo da cena em OpenVDB (gás, superfície do líquido) ou PLY (partículas do líquido, com ou sem whitewater) no caminho do node (// = a pasta do .tlend, # = os dígitos do quadro).
- Forças são campos de força da cena: uma força ligada a uma simulação empurra todas as simulações e partículas da cena; solta, ela não empurra nada.
- O arquivo .tlend guarda a árvore (v76); {key:NODE_ADD} adiciona nodes por categoria, N mostra os ajustes do node ativo e passar o mouse no título de um node diz o que ele faz.
@see smoke liquids deformable-terrain particles force-fields shader-editor

## Multidões e a aba Crowd {#crowd-nodes}
@tags multidao crowd agentes personagens pessoas andar correr parado desviar repelente paredes caminho alvo root motion anim graph nodes
A aba Crowd monta multidões com nodes: a vista 3D, os Nodes de multidão ao lado do editor AnimGraph, a linha do tempo com o cache e as Propriedades. Uma multidão é feita a partir dos personagens e objetos da cena, sem copiar nada: cada agente toca as animações do seu tipo, anda pelo chão e desvia dos outros, dos repelentes e das paredes.
- Comece pela Demonstração (a árvore vazia, ou cabeçalho > Templates): uma cena com terreno, muros, uma fonte, um alvo e um caminho, dois personagens com Idle, Walk e Run e duas multidões. Os outros templates fazem só os nodes, com o objeto ativo como agente.
- O fluxo: Tipos de agente (cada um com o seu Anim graph de multidão), Distribuir, Chão e os comportamentos (Movimento, Desviar dos outros, Repelente, Paredes e obstáculos) entram numa Simulação de multidão. Cada simulação é uma multidão; várias podem dividir os mesmos personagens.
- Tipos de agente: um personagem é uma armature com as malhas que ela deforma ou que são filhas dela; um objeto (uma mala, um carrinho) anda sem animação. O peso diz a parte de cada tipo; escala, cor, matiz e um tempo aleatório variam cada agente. Os eixos para frente (+X) e para cima (+Z) dizem como o personagem está no arquivo.
- Anim graph de multidão: o AnimGraph do Tlender rodado por agente, com os parâmetros speed, moving, turn e random. Novo cria Parado <-> Locomoção pela velocidade com um blend space 1D de andar e correr; Editar abre o grafo no editor AnimGraph ao lado.
- Root motion: o osso raiz que anda nos clipes é reconhecido e a sua velocidade medida; o clipe toca no lugar e o deslocamento move o agente, somado ciclo a ciclo: ao repetir a animação o agente nunca volta para trás. Com Seguir a velocidade a reprodução acelera ou desacelera até a velocidade real do agente, e os pés não deslizam.
- Desvio: cada agente antecipa o encontro com os vizinhos e desvia antes; os repelentes (esfera ou caixa, mesmo animados) não deixam ninguém nascer nem entrar; as paredes são vistas por raios à frente e o agente desliza por elas sem atravessar. O Chão prende os agentes ao terreno, seguindo o relevo.
- Play: a multidão é simulada com a linha do tempo (cada quadro fica no cache, a barra da linha do tempo mostra), salta para qualquer quadro e é igual em toda vez que roda. Bake guarda o intervalo e trava a multidão até Liberar. Na viewport milhares de agentes são desenhados na GPU a partir do cache de poses dos tipos; o render (CPU, GPU e Tempo real) usa as mesmas poses.
- O arquivo .tlend guarda a árvore (v86); a multidão é simulada de novo ao abrir.
@see animgraph-overview animgraph-editor simulation-nodes

## Tecidos {#cloth}
@tags tecido pano roupa cloth garment bandeira cortina toalha costura pressao almofada fixar pin autocolisao vento gpu
O modificador Cloth simula a malha como tecido, com os ajustes do Cloth do Blender (Propriedades > Física > Tecido). A simulação roda na GPU quando há uma (Vertex Block Descent, o mesmo método na CPU) e avança com a timeline: cada quadro tocado fica no cache; voltar mostra o cache, pular para a frente simula os quadros do meio.
- Predefinição: Algodão, Jeans, Couro, Borracha e Seda (as do Blender) e Lã, Lona, Chiffon, Malha, Náilon, Veludo e Almofada.
- Rigidez e Amortecimento: tensão, compressão, cisalhamento e dobra, como no Blender; Trama / urdume deixa o tecido mais mole num sentido do mapa UV (camisetas de malha).
- Forma: o Grupo de fixação prende os vértices pintados (Weight Paint) à animação da malha (personagens, mastros); Costura junta as arestas soltas da malha (os moldes de uma roupa); Encolher encolhe ou estufa; Amarras de longo alcance não deixam o tecido pendurado esticar mais do que o material.
- Colisões: os objetos com Colisão (os próprios do personagem, deformados pela armature) empurram o tecido para fora pela Distância; o painel Colisão do colisor tem a espessura, o atrito e o amortecimento para tecidos. Autocolisão impede que as dobras se atravessem. Nenhuma aresta estica mais de 35% (limite de esticamento), mesmo com o tecido preso pelo atrito num colisor; nas quinas de mesas e caixas o tecido escorrega sem esticar.
- Pressão: infla um tecido fechado (almofadas, balões).
- Cache: o intervalo, Bake (todo o intervalo, trava os ajustes até Liberar bake), Limpar cache e Aplicar a forma atual (a forma simulada vira a malha: congela a pose).
- Adicionar > Simulação > Tecidos: Bandeira (com vento), Cortina (com pregas), Toalha na mesa e Tecido sobre o objeto; Objeto > Efeitos rápidos > Roupa no personagem (selecione as roupas e, por último, o corpo).
@see soft-bodies ropes collision force-fields

## Corpos macios {#soft-bodies}
@tags corpo macio soft body gelatina borracha carne balao espuma volume meta goal
O modificador Soft Body deixa a malha mole e elástica: Gelatina, Borracha, Carne, Balão de água e Espuma (Predefinição). Os ajustes seguem o Soft Body do Blender (massa, atrito, meta, arestas) e mais o Volume do Tlender: Manter a forma (grupos de casamento de forma, que voltam a malha à forma original) e Manter o volume (pressão interna).
- Meta: com o grupo de vértices, a malha segue a animação com a força pintada (carne presa aos ossos).
- Colisões: com os objetos que têm Colisão, e autocolisão.
- Adicionar > Simulação > Corpos macios cria uma gelatina ou uma bola sobre um chão; Efeitos rápidos > Corpo macio nos selecionados.
@see cloth collision

## Cordas, cabos e mangueiras {#ropes}
@tags corda cabo mangueira barbante rope cable hose fio linha curva
O modificador Rope simula as arestas soltas da malha como cordas e mostra um tubo em volta delas (Lados do tubo 0: só as linhas). Corda, Cabo, Mangueira e Barbante mudam a rigidez de estiramento, dobra e torção, o raio e a massa por metro.
- Fixação: o grupo de vértices prende pontos; Início preso a / Fim preso a fazem as pontas seguirem outros objetos.
- Colisões: com os objetos que têm Colisão, pelo raio da corda. A corda não estica mais de 5% e resiste a dobrar já reta (um cabo ou uma mangueira ficam firmes, não balançam como barbante); o tubo segue a corda sem girar de repente.
- Adicionar > Simulação > Cordas cria uma corda no cursor 3D presa pela ponta; Efeitos rápidos > Corda a partir da curva faz da linha de cada curva selecionada uma corda.
@see cloth collision

# Referência {#reference}
Tabelas e detalhes para consulta.

## Editor de texto {#text-editor}
@tags editor de texto script python executar alt+p cores de sintaxe completar texto roteiro automacao
O Editor de texto (menu de editores, grupo Ajuda) escreve e roda scripts em Python. Precisa de um Python 3.10 ou mais novo instalado no computador; sem ele o editor abre e edita, mas não executa.
- Novo (Alt+N), Abrir (Alt+O), Salvar (Alt+S), Salvar como e Fechar. Os textos são arquivos .py no disco; não entram no arquivo da cena.
- Executar script (Alt+P): roda o texto. O que ele imprimir aparece no Console Python; se der erro, a linha fica marcada em vermelho e o programa continua normal.
- Cores de sintaxe, números de linha, recuo automático depois de dois-pontos, Tab vira quatro espaços.
- Ctrl+Espaço completa a palavra antes do cursor (por exemplo tlender.ops.obj).
- Dentro do script, import tlender dá acesso aos comandos (tlender.ops), aos dados da cena (tlender.data), a eventos (tlender.handlers) e a menus e painéis próprios (tlender.ui).
- Um script preso num laço sem fim para segurando Esc por um segundo.
- **Exemplos** abre os scripts que vêm com o programa (escada por medidas, renomear em lote, distribuir objetos, bola quicando, relatório da cena), como cópias: os que criam um painel o põem na barra lateral (N), aba Scripts.
- Os painéis de script (tlender.ui.panel) têm texto, botão de comando, botão de função, propriedade, controle deslizante (slider), separador e campos próprios: número (number), caixa de marcar (checkbox), texto (text_field) e lista de escolha (choice), lidos com value("chave"). same_line() põe o próximo item na mesma linha e tlender.ui.language() diz o idioma da interface.
@see python-console shortcuts

## Extensões {#extensions}
@tags extensao extensoes addon plugin instalar zip pasta manifesto ligar desligar excluir python seguranca exemplo
Uma extensão é um script em Python que se instala e fica no programa. Em Preferências > Extensões:
- **Instalar .zip...** ou **Instalar pasta...**: a extensão é conferida e copiada. Instalar não executa nada e ela chega **desligada**. Nada é baixado da internet.
- Para ligar, marque a caixa e confirme o aviso: **ligar roda o código da extensão no seu computador**, que pode ler, mudar e apagar arquivos, usar a rede e abrir programas. Só ligue o que vem de quem você confia. Ligada, ela roda sempre que o Tlender abrir.
- Desmarcar a caixa desliga: os menus, painéis e eventos dela saem. **Excluir** apaga a pasta instalada.
- Abrir um arquivo de cena nunca liga uma extensão. Uma extensão que fechar o programa enquanto carrega é desligada na abertura seguinte. A variável TLENDER_EXTENSIONS=none abre sem nenhuma.
- O pacote tem na raiz (ou dentro de uma pasta só, no zip) o arquivo tlender_extension.json com os campos name, version e author; description, id e main (o padrão é main.py) são opcionais. A função unregister(), se existir, é chamada ao desligar.
- Pacotes com caminhos para fora da própria pasta, com atalhos de pasta, com mais de 500 arquivos, um arquivo acima de 16 MB, mais de 48 MB desempacotados ou um zip acima de 24 MB são recusados inteiros.
- Há uma extensão de exemplo na pasta data/script_examples/extensao_exemplo, ao lado do programa.
- No Tlender Mobile os scripts em Python ainda não rodam.
@see text-editor python-console

## Console Python {#python-console}
@tags console python linha de comando interativo tab completar historico resultado script
O Console Python (menu de editores, grupo Ajuda) executa uma linha de Python por vez e mostra o resultado.
- Digite e aperte Enter. Uma expressão mostra o valor; as variáveis ficam guardadas entre as linhas.
- O módulo tlender já está disponível: tlender.ops.object.add(type="cube"), tlender.data.objects[0].location.
- Tab completa; seta para cima e para baixo trazem as linhas anteriores.
- Blocos (for, def, if) continuam nas linhas seguintes com o aviso "..."; uma linha vazia termina o bloco.
- Limpar apaga o que está na tela; Reiniciar esquece as variáveis.
- A saída dos scripts rodados pelo Editor de texto também aparece aqui.
@see text-editor shortcuts

## Bakes das simulações: fila, segundo plano e cache em disco {#sim-bakes}
@tags bake fila segundo plano cache disco tlsim simulacao retomar continuar interrompido memoria orcamento tecido corpo macio corda
O bake grava todos os quadros de uma simulação para ela não ser simulada de novo. Em Física > Simulações da cena:
- **Bake em segundo plano** põe o bake de todas as simulações na fila; **Na fila**, ao lado de cada simulação, põe só o dela. A fila roda um pouco a cada quadro da interface: a janela continua respondendo, a cena fica no quadro em que você está e o andamento aparece no canto (com cancelar). **Parar a fila** interrompe.
- Tecidos, corpos macios e cordas gravam cada quadro, assim que termina, num arquivo **.tlsim** em `<arquivo>_sim/<TIPO>/<objeto>.<modificador>.tlsim`, ao lado do .tlend. Se o bake for interrompido (Parar a fila, cancelar, fechar o programa, faltar luz), pedir o bake de novo **continua do último quadro inteiro**, sem simular de novo o que já está no arquivo, e o resultado é o mesmo de um bake sem parar. Mudar um ajuste, a malha ou o que a simulação recebe (um colisor movido) faz o bake recomeçar do início.
- Ao abrir a cena de novo, um bake inteiro no .tlsim é mostrado direto do arquivo: nada é simulado, na vista e no render (também pelo `tlender.exe --render`). Um bake pela metade não vale como bake; ele só serve para continuar.
- Cena que ainda não foi salva: o bake fica numa pasta temporária e vai para `<arquivo>_sim/` quando a cena é salva pela primeira vez. Renomear o objeto ou o modificador depois do bake faz o arquivo não ser mais encontrado ao reabrir.
- **Liberar bake** (e Liberar bakes) apaga o arquivo junto com o bake.
- Os quadros lidos dos arquivos ficam na memória dentro de um limite só para o programa inteiro (Preferências > Salvar e carregar > Bakes de simulação > Memória dos bakes, 1024 MB): os mostrados há mais tempo saem primeiro e são lidos de novo do disco quando voltam. A linha "Bakes na memória" do painel mostra o uso.
- As outras simulações (fumaça, líquidos, terreno, hair, corpos rígidos, multidões, partículas) entram na fila com o bake de uma vez só, com a barra de progresso, e continuam gravando no formato próprio de cada uma.
- Sem abrir a janela: `tlender.exe --bake cena.tlend` faz o bake de todas as simulações que gravam .tlsim (veja Renderizar pela linha de comando). Um bake feito assim aparece pronto quando a cena é aberta no programa.
@see cloth soft-bodies ropes command-line

## Colisores por SDF na GPU {#sim-gpu-colliders}
@tags colisor colisores sdf gpu distancia grade personagem skinning fumaca liquido hair cabelo obstaculo simulacao
Em Física > Simulações da cena, a caixa **Colisores por SDF na GPU** faz a fumaça, o líquido e o hair (os solvers da GPU) receberem os colisores como grades de distância com sinal feitas na GPU, em vez de cada simulação voxelizar a malha na CPU.
- Um personagem deformado só pelo modificador Armature sai do skinning da GPU direto para a grade: só as matrizes dos ossos sobem a cada quadro e a malha deformada não é calculada na CPU. A grade traz também a velocidade da superfície, então um braço que se move empurra a fumaça e a água.
- Objeto rígido: os vértices sobem uma vez e depois só a matriz. Malha com outros modificadores, shape keys, Preservar volume ou Músculos e gordura: os vértices que a CPU deformou sobem a cada quadro e a grade continua sendo feita na GPU.
- Fumaça: os objetos com Colidir e forma Malha. Líquido: os Obstáculos comuns (os invertidos, os planos finos, os grudentos e os corpos que flutuam continuam na CPU). Hair: os objetos com Colisão, quando todos os cabelos simulados usam o solver realista na GPU.
- Malha aberta: onde ela não fecha, vira uma casca com a espessura de uma célula (no líquido, a Espessura da superfície do obstáculo).
- Até 8 colisores por simulação viram grade; os outros seguem na CPU. O terreno deformável ainda voxeliza os colisores dele na CPU.
- Desligada (o padrão), nada muda: cada simulação voxeliza os colisores na CPU como antes. A opção é salva com a cena.
@see smoke liquids hair-dynamics sim-bakes

## Simulação dirigida: forma-alvo, segurar o quadro e pincel de velocidade {#sim-directed}
@tags simulacao dirigida forma alvo letra logotipo fumaca segurar quadro pincel velocidade traco forca vento keys direcao de arte
No painel do domínio de fumaça (Física), a seção **Simulação dirigida** deixa dirigir a fumaça em vez de só esperar o que a física faz. Vale para o solver da GPU.
- **Forma-alvo**: escolha uma malha (uma letra, um rosto, um logotipo). A fumaça que está fora é levada para dentro da forma, espalha-se por ela inteira e fica lá. **Velocidade de juntar** diz a que velocidade ela é levada (no máximo perto de uma célula por passo); **Grudar na forma** tira a velocidade do gás dentro da forma e na superfície (abaixo de 0,8 a fumaça escapa e volta, e a quantidade cresce). **Começa no quadro** e **Peso cheio no quadro** fazem a forma entrar aos poucos; **Solta no quadro** faz a forma largar a fumaça (0: nunca).
- A fumaça não é criada nem perdida ao ser juntada: o que o emissor soltou é o que enche a forma. Para a forma aparecer, emita por alguns quadros e deixe juntar.
- **Segurar o quadro**: até o quadro escolhido o movimento da fumaça fica travado (o emissor continua emitindo); nesse quadro ela é solta e segue a física. **Quanto segura** em 1 trava de vez; menor, só freia.
- **Pincel de velocidade**: clique em **Pintar o rumo na Vista 3D** e arraste com o botão esquerdo na vista, de preferência com a timeline tocando. O traço fica no plano de frente para a vista que passa pelo centro do domínio. Ao soltar, ele vira uma força animada: um Empty chamado "Traço de velocidade" com um campo de Vento que anda pelo traço, com uma key de posição, rotação e escala por quadro. A simulação roda de novo e segue o traço. Com a timeline parada, o traço é espalhado pelos **Quadros com a timeline parada**. Esc ou o botão direito descartam o traço; um Ctrl+Z desfaz a força.
- As keys do traço são animação comum: dá para mover, apagar e ajustar no Dope Sheet e no Graph Editor, e mudar a **Força do traço** e o **Alcance do traço** no campo de força do Empty. Fora dos quadros do traço a escala do Empty é zero, e um campo de força com escala zero não age.
@see smoke sim-gpu-colliders

## Tecido de produção: rasgar, cortar e molas internas {#cloth-tear}
@tags tecido pano rasgar rasgo cortar corte faca curva caminho solda molas internas almofada producao
No painel do Tecido (Física) há duas seções para roupa e pano de produção.
- **Rasgar e cortar**: escolha em **Curva do rasgo** uma curva (ou qualquer objeto com arestas) posta sobre o pano; as arestas do tecido debaixo dela viram o caminho. Também vale um **Grupo do rasgo**: as arestas entre os vértices do grupo. Nada muda no pano enquanto ele está inteiro.
- **Abertura que rasga**: um ponto do caminho abre quando os dois lados dele são puxados para mais longe um do outro do que essa distância; o rasgo corre pelo caminho conforme a força chega. Valor menor rasga mais fácil; 0 não rasga pela força.
- **Cortar no quadro**: a partir desse quadro o caminho inteiro é cortado de uma vez, como com uma faca. Use com a Abertura em 0 para um corte limpo no quadro certo.
- O rasgo funciona com a timeline tocando, com o personagem animado, na CPU e na GPU, e fica guardado no cache: voltar a um quadro anterior mostra o pano inteiro e avançar mostra o rasgo de novo. A linha abaixo dos campos diz quantos pontos o caminho tem e quantos estão abertos.
- O caminho é tirado de onde a curva está sobre o pano; mover a curva recomeça a simulação. Um caminho que termina no meio do pano deixa a ponta de dentro inteira.
- **Molas internas** (como as do Blender): numa malha fechada, cada vértice é ligado por uma mola ao vértice do outro lado do volume, e a peça mantém o corpo sem usar pressão. **Comprimento máximo** limita a distância (0: sem limite), **Desvio máximo** é o ângulo em volta da normal para dentro em que o outro lado é procurado, **Rigidez interna** é a força das molas, na mesma unidade da Tensão.
@see cloth sim-bakes

## Multidão foge do fogo e da água {#crowd-flee}
@tags multidao fugir fogo agua onda perigo fumaca liquido navmesh panico predefinicao foge
O node **Fugir do perigo** (Nodes de multidão > Adicionar > Comportamento) liga a multidão às simulações da cena: ela lê a temperatura dos domínios de fogo e fumaça e o nível dos domínios de líquido, sem nada para montar à mão.
- Ligue o node em Comportamentos da Simulação de multidão. Com uma **Navmesh**, o perigo encarece o caminho e a multidão contorna o fogo antes de chegar nele (**Custo na navmesh**). Perto do perigo (**Distância de reação** e **Sensibilidade**), o agente corre para longe (**Velocidade de fuga**) e continua por um tempo depois que ele fica para trás (**Tempo para acalmar**); depois volta ao que estava fazendo.
- **Temperatura perigosa** e **Profundidade perigosa** dizem o que conta como perigo. Funciona com a multidão parada, sem node de Movimento.
- Duas predefinições prontas em Templates: **Multidão foge do fogo** (a multidão vai até a saída com uma fogueira no caminho) e **Multidão foge da onda** (a multidão parada no seco e uma onda que vem). Elas usam o personagem ativo como agente (ou criam um) e montam o domínio de fumaça ou de líquido junto.
- A leitura acontece a cada quadro simulado e custa perto de 1 ms; o líquido é lido do último quadro que ele guardou (um quadro de atraso). Ao pular quadros na timeline, a multidão lê as simulações do quadro em que a cena está.
@see crowd-nodes smoke liquids

## Shots e fila de render do episódio {#shots}
@tags shots corte câmeras episódio fila de render movie render queue acumulação motion blur vídeo final sequenciador
Aba Saída > Shots. Um shot é um trecho da cena (primeiro e último quadro) filmado por uma câmera: a lista de shots é o corte do episódio. Uma cena sem shots funciona como sempre, com uma câmera só.
- Novo shot cria um shot depois do último, filmado pela câmera ativa. Em cada linha: o interruptor (entra na fila de render), o nome (também o nome da pasta e dos arquivos), os quadros, a câmera, ir ao shot e remover.
- O corte segue os shots: em cada quadro, a câmera do render (F12, animação, linha de comando) e da vista de câmera é a do shot que contém o quadro. Fora dos shots vale a câmera de sempre.
- Renderizar os shots em fila: grava a fila ao lado da cena salva (cena.fila.txt) e roda em outro processo, sem prender o programa. Cada shot vai para a sua pasta (<pasta da saída>/<shot>/<shot>_0001.png...). Se o render parar (fechar o programa, faltar luz), rodar de novo continua do quadro em que parou.
- Sub-quadros por quadro (acumulação): cada quadro é a média de vários renders espalhados pelo obturador do Desfoque de movimento. Dá motion blur e anti-aliasing no tempo em qualquer motor; cada sub-quadro é um render inteiro, então o tempo multiplica.
- Vídeo final (.mp4): quando todos os quadros estiverem prontos, os shots são juntados na ordem do corte num vídeo ao lado da cena (sem som: junte o som no Sequenciador).
- Shots renderizados para o sequenciador: cada shot com quadros prontos vira uma faixa de sequência de imagens no Sequenciador, no quadro em que começa, para editar o episódio com som e transições.
- Pela linha de comando: `tlender.exe --render cena.tlend --shots --accum 8 --video "//episodio.mp4"` (ou a mesma linha num arquivo de fila, com `--queue`).
@see command-line motion-blur

## Takes {#takes}
@tags takes take system variações câmera materiais visibilidade render cinema 4d
Aba Saída > Takes. Um take é uma variação da mesma cena: outra câmera, outros materiais, objetos escondidos ou mostrados no render e, se quiser, outras amostras e outra porcentagem de resolução. A cena como está é a versão principal; nada muda nela enquanto um take não for aplicado.
- Novo take guarda o que a cena mostra agora: a câmera de agora e, dos objetos selecionados (todos, sem seleção), o material de cada slot e a visibilidade no render. Monte a variação (troque materiais, esconda objetos, escolha a câmera), clique em Novo take e volte a cena ao que era com Desfazer.
- Em cada take: o interruptor (entra na fila de todos os takes), o nome (também a pasta e os arquivos), a câmera, Aplicar (os ajustes do take passam a valer na cena, num passo de desfazer), Capturar (regrava o take com o que a cena mostra agora) e remover; embaixo, amostras e porcentagem só do take (0 usa as da cena).
- Na fila de render: `tlender.exe --render cena.tlend --takes` renderiza cada take ligado na pasta dele (<pasta da saída>/<take>/<take>_0001.png...) e continua de onde parou; `--take "nome"` renderiza a cena com um take só.
- Um shot pode escolher o take dele (na linha do shot, em Shots): o shot é renderizado com os materiais e a visibilidade desse take.
Os ajustes guardam os nomes do objeto e do material: renomear acompanha; um objeto ou material apagado é pulado e avisado.
@see shots command-line

## Lookdev: turntable, variantes e A/B {#lookdev}
@tags lookdev turntable girar camera variantes takes comparar a/b snapshot render lado a lado
A aba Lookdev (no + das abas; não está entre as abas padrão) junta o que se usa para aprovar um material ou um modelo: a vista 3D com a linha do tempo, o Editor de Imagem e as Propriedades. A barra lateral da vista abre na aba Lookdev:
- Turntable: com o objeto ativo, Criar turntable põe um Empty "Turntable <objeto>" no centro dele, com a rotação Z indo de 0 a 360 graus em linha reta em Quadros (a partir do primeiro quadro da cena), e uma câmera filha dele que enquadra o objeto a partir da Elevação. O intervalo da cena vira a volta. Para renderizar: deixe a câmera do turntable ativa e use Renderizar animação. Criar de novo reaproveita o Empty e a câmera.
- Variantes: os takes da cena (painel Takes: material por slot, câmera, visibilidade); um clique aplica a variante.
- Comparar A/B: depois de um render (F12), Guardar o render como A (ou B) guarda a imagem com o nome do take aplicado. Divisão escolhe onde A termina; Comparar lado a lado grava A à esquerda e B à direita, com uma linha branca entre elas, num PNG da pasta temporária e o abre no Editor de Imagem; a diferença média aparece no painel. As imagens A e B não vão no .tlend.
@see takes

## Painel do episódio {#episode}
@tags episódio série cenas shots estado playblast prévia notas roteiro pastas somente leitura
Janela > Episódio... Lista as cenas de um episódio da série a partir das pastas dele, só para leitura: o programa não grava, não move e não apaga nada nessas pastas.
- Pasta da série: onde ficam os anos (por exemplo D:/Projetos/.../Serie). Escolha o Ano e o Episódio; Atualizar lê as pastas de novo.
- O programa espera, na pasta do episódio: o roteiro (NN_Roteiro.docx), Shots/Scene_XX.blend (o layout de cada cena), Preview/Scene_XX.mp4 (a prévia), Animacao/Scene_XX_vNN.blend e Scene_XX_vNN_playblast_....mp4 (as versões da animação e os playblasts), e as pastas Characters, Maps e Audios.
- Para cada cena: o estado (Layout, Prévia, Animação vNN, Playblast vNN: até onde a cena chegou), o arquivo de layout, a prévia, a última versão da animação com o número de versões, e o playblast. Ver abre o vídeo no player do sistema. Se o playblast mais novo for de uma versão anterior, o painel avisa.
- Notas: clique numa cena e escreva. As notas ficam na pasta de configurações do programa (uma por episódio), não na pasta da série.
- Em cima: quantas cenas estão em cada estado, o roteiro e quantos personagens, cenários e áudios o episódio tem. Embaixo: os outros vídeos da pasta Preview (layout e animação do episódio).
@see shots

## Referências com namespaces {#references}
@tags referência namespace link ligar personagem duas vezes edição local override proxy maya references
Arquivo > Ligar... A referência é um link para outro arquivo .tlend: os objetos, materiais e ações dele entram na cena e continuam vindo do arquivo de origem (ver Pipeline).
- Namespace: o prefixo dos nomes da referência. Com o namespace heroi, o objeto Corpo do arquivo entra como heroi:Corpo, o material Pele como heroi:Pele. Sugerir preenche um namespace livre a partir do nome do arquivo.
- O mesmo arquivo pode ser referenciado mais de uma vez, cada vez com um namespace diferente: dois do mesmo personagem na cena, cada um com o seu rig, a sua malha e as suas edições. Sem namespace, um arquivo só pode ser ligado uma vez.
- Edições gravadas: o que você muda numa referência (posição, pose, animação, materiais, conforme o departamento do arquivo) fica guardado como diferença em relação ao arquivo de origem. Quando o arquivo de origem é salvo de novo, Recarregar traz o personagem novo e reaplica as suas edições, em cada referência separadamente.
- Proxy leve: a referência entra com malhas reduzidas e materiais simples para animar leve; o arquivo de origem continua com a malha cheia.
- Remover uma referência não mexe nas outras do mesmo arquivo.
@see pipeline
## Modelagem do gás e look pós-simulação {#smoke-shaping}
@tags perturbacao disturbance retalhamento shredding explosao frente turbulenta detalhe look pos simulacao ganho contraste erosao fumaca fogo
No painel do domínio de fogo e fumaça (Física), dois grupos de ajustes dão forma ao gás. Todos nascem desligados: uma cena antiga simula e renderiza como antes.
- **Perturbação** (painel Turbulência): empurrões aleatórios pequenos que quebram a superfície lisa do gás sem mudar para onde ele vai. É o que deixa a frente de uma explosão turbulenta em vez de uma bola lisa. **Tamanho da perturbação** é o tamanho dos blocos do empurrão (use de 2 a 4 voxels); **Só na frente** em 1 limita o efeito à borda do gás que avança para o ar limpo (a casca da explosão) e em 0 espalha por todo o gás. O valor é uma aceleração em m/s²: para uma explosão comece em 10. A frente turbulenta se mistura com o ar e a bola cresce um pouco (16 a 21% no teste de referência).
- **Retalhamento** (painel Turbulência): empurra o gás ao longo da variação de calor, juntando onde a borda é nítida e esticando onde é suave. Puxa chamas e fumaça quente em línguas. Também em m/s²: comece em 20.
- Os dois valem no solver da GPU e no da CPU, com o mesmo resultado, e mexer neles simula de novo.
- **Look pós-simulação** (painel próprio): muda o que os renders leem, sem simular de novo. **Ganho da fumaça** e **Ganho da chama** multiplicam a densidade e a chama; **Contraste da fumaça** acima de 1 faz a fumaça rala sumir primeiro e deixa o miolo denso; **Erosão** tira fumaça com um ruído do **Tamanho da erosão**, deixando as bordas recortadas. Os ganhos aparecem também na vista Sólido; o contraste e a erosão, nos renders (Ray Tracing, Render X e Tempo real).
@see smoke sim-directed

## Fogo como fonte de luz e volumes com várias luzes na vista {#fire-light}
@tags fogo fogueira luz iluminar cena personagem tempo real volume vista luzes varias explosao emissao
- **Ray Tracing e Render X**: o fogo já ilumina a cena sozinho. O que o volume emite chega às superfícies pelos saltos da luz, sem nenhuma opção.
- **Tempo real**: ligue **Luz do fogo > Iluminar a cena** no painel do volume (o domínio de fogo e fumaça ou um arquivo OpenVDB). O que o volume emite é resumido em algumas luzes (**Luzes do fogo**, de 1 a 8; 4 por padrão) postas onde está a chama, com a cor e a força dela, e descontando o que a fumaça em volta absorve. Essas luzes iluminam o personagem, o chão, a névoa e a própria fumaça, com sombra. O valor é um ganho: 1 é o que o volume emite; 0 desliga (o padrão).
- As luzes são refeitas quando a cena é convertida, então acompanham a simulação quadro a quadro. Mais luzes seguem melhor a forma do fogo.
- Medido na cena de teste (uma sala escura iluminada só pelo fogo): com um fogo que só emite, a luz no personagem fica a 14% da do Ray Tracing; com a predefinição Fogueira simulada, o Tempo real sai cerca de 60% mais claro, porque a absorção da fumaça é uma estimativa. Baixe o ganho se precisar igualar os dois motores.
- **Volumes na vista** (Sólido e Prévia do material): a fumaça passa a ser iluminada por até quatro luzes da cena, cada uma com a sua sombra dentro do volume. A primeira luz visível continua como antes; as seguintes entram pela força com que chegam ao volume.
@see smoke volume-objects realtime

## Estilizado e mágico: volume toon, rastro mágico e luz divina {#stylized-vfx}
@tags toon cartoon desenho faixas volume fogo fumaca estilizado magico rastro trilha magia luz divina god rays feixes raios crepusculares
Três recursos para efeitos estilizados. Nenhum muda uma cena que já existe.
- **Volume toon**: no domínio de fogo e fumaça, painel **Look pós-simulação**, **Faixas toon** (de 2 a 8; 0 desliga). A fumaça, a chama e a temperatura passam a ter só esse número de níveis, em faixas chapadas como num desenho animado. Vale na vista, no Tempo real e nos renders, e não simula de novo: dá para trocar o número de faixas com a simulação pronta. Com poucas faixas (2 ou 3) e a cor do fogo Roxo, Azul ou Verde, fica um fogo de jogo ou de anime.
- **Rastro mágico**: selecione um objeto animado (malha ou curva) e use Objeto > Efeitos rápidos > **Rastro mágico** (ou Adicionar > Simulação > Fogo e fumaça). O objeto vira emissor de um fogo frio que some em cerca de um segundo, e o domínio é criado em volta do caminho inteiro da animação (do quadro inicial ao final da cena). Toque a timeline: o objeto deixa o rastro por onde passa. A cor é a do fogo mágico (Roxo); troque em Cor do fogo. Para o rastro iluminar a cena no Tempo real, ligue Luz do fogo.
- **Luz divina**: na aba Lighting, em Predefinições de luz, **Luz divina** adiciona um holofote quente que passa por folhas (gobo) e tem o próprio volume de luz ligado: os feixes aparecem no ar sem precisar de névoa, e os objetos cortam os feixes. Ajuste a densidade, o alcance e o ruído no painel Luz volumétrica da luz.
@see smoke smoke-shaping fire-light lighting

## Texto 3D, Loft e Spline Wrap {#text3d}
@tags texto 3d letras fonte extrusão bevel chanfro loft seções superfície spline wrap dobrar ao longo da curva cinema 4d
Três ferramentas de motion graphics, no menu Adicionar > Curva (Modo Objeto):
- Texto 3D: uma curva com os contornos de um texto numa fonte do sistema (Arial no Windows, por padrão), já com 0,1 m de profundidade e um chanfro pequeno. Na aba Dados, o painel Texto muda o texto (várias linhas), a fonte (um arquivo .ttf ou .otf), o tamanho, o espaço entre letras e entre linhas e o alinhamento. A profundidade e o chanfro são os de qualquer curva: Geometria > Extrusão e Bevel. Converter > Malha deixa o texto como malha.
- Loft pelas curvas selecionadas: selecione duas ou mais curvas (as seções), na ordem, com a última ativa; nasce uma malha "Loft" que passa por todas elas, suave entre uma e outra. Seções fechadas (círculos) ganham tampas nas pontas.
- Spline Wrap: dobra a malha ao longo de uma curva. Selecione a curva, depois a malha (ativa) e use Spline Wrap na malha ativa, ou adicione o modificador Spline Wrap (grupo Deformar). Ajustes: a curva, o eixo da malha que segue a curva, Manter o comprimento (a malha anda sobre a curva com o tamanho dela) ou esticar a malha entre De e Até, o deslocamento ao longo da curva (anime para a malha correr pela curva), envelope e grupo de vértices.
@see modifiers

## Whitewater na GPU e shader de espuma {#liquid-whitewater-gpu}
@tags whitewater espuma spray bolhas gpu liquido agua shader material atributo foam represa onda
- **Whitewater na GPU** (domínio do líquido, painel Whitewater): faz o spray, a espuma e as bolhas na GPU, onde as partículas do líquido já estão. Sem a opção, a cada quadro as partículas voltam da GPU para a CPU para o whitewater ser feito lá; com ela, nada do líquido volta: só o resultado (a posição e o tipo de cada partícula de whitewater, já comprimidos para o cache). O método é o mesmo da CPU (ar preso, cristas e energia), e o whitewater sai igual. Nasce desligada; vale quando o solver do líquido está na GPU.
- As estatísticas do painel Cache mostram onde o whitewater foi feito e o tempo dele no último quadro.
- **Shader de espuma** (mesmo painel): troca o material do domínio por **Água com espuma**, que vira espuma branca onde a superfície tem o atributo `foam` (o whitewater perto dela), e põe o material **Espuma** num slot novo do domínio, com que as esferas do whitewater são renderizadas. Os dois materiais também estão em Propriedades > Material > Predefinição..., no grupo Líquidos. Apertar de novo reaproveita os materiais e o slot.
@see liquids sim-gpu-colliders

## Oceano FFT, rastro de barco e tanque FLIP {#ocean}
@tags oceano mar ondas fft tessendorf espectro phillips pierson moskowitz jonswap vento espuma horizonte lod barco rastro kelvin tanque flip
- **Adicionar > Simulação > Líquidos > Oceano**: um plano vira um mar que vai até o horizonte. As ondas são as de um espectro de vento (Pierson-Moskowitz por padrão; JONSWAP para mar com pista curta de vento; Phillips, o clássico), com a dispersão da profundidade, cristas encrespadas e espuma onde a superfície dobra. O papel do modificador Líquido é **Oceano**; nada é simulado: cada quadro é calculado na hora, em poucos milissegundos.
- **Painel Oceano**: Espectro, Vento (m/s) e Direção do vento, Pista do vento (JONSWAP), Profundidade, Ondas encrespadas, Amplitude, Cortar ondas menores que, Espuma e Cobertura da espuma, **Repetir a cada** (o mar se repete exatamente depois desse tempo: bom para loops) e Semente.
- **Bloco e horizonte**: as ondas vêm de um bloco que se repete (Tamanho do bloco, Resolução da FFT). A malha é um disco em volta da câmera da cena (**Seguir a câmera**) com anéis cada vez mais espaçados até o **Raio até o horizonte**: perto tem detalhe; longe, as ondas menores que o espaçamento são suavizadas em vez de virarem ruído.
- **Rastro**: todo colisor do líquido que anda na altura do mar deixa o rastro de Kelvin (a cunha de 19,5° atrás do barco, com as ondas transversais e as divergentes; segue o caminho, mesmo em curva) e uma faixa de espuma. Ajuste em Altura do rastro e Duração do rastro.
- A malha tem o atributo `foam` (espuma das cristas e do rastro): com o material **Água com espuma** (o padrão do Oceano) a espuma aparece nos renders.
- **Barco no oceano** e **Barco no oceano com tanque FLIP** (mesmo menu): o barco atravessa o mar a 8 m/s. Na versão com tanque, um domínio de líquido achatado (30 x 12 m) fica no caminho com **Tanque no oceano** ligado (painel Avançado do domínio): o oceano abre um buraco para ele e fica plano perto das bordas, e dentro do tanque a água do FLIP espirra em volta do casco, com whitewater e o shader de espuma. O tanque é calmo: as ondas do oceano não entram nele.
@see liquids liquid-whitewater-gpu

## Receitas de VFX de um clique {#vfx-recipes}
@tags receita vfx um clique explosao destrocos predio desabando demolicao mar se abre moises coluna de fogo barco oceano cena pronta
Em **Adicionar > Simulação > Receitas de VFX**, cada item monta uma cena inteira com o que o programa já tem: o efeito, o chão quando precisa, uma luz se a cena não tiver, a câmera da cena enquadrando o efeito (a primeira câmera é movida; uma é criada se não houver) e o intervalo de quadros. É só tocar a linha do tempo e renderizar.
- **Explosão com destroços**: uma explosão no chão (com a frente turbulenta e a Luz do fogo) joga um bloco de concreto fraturado em pedaços, com lascas a cada quebra.
- **Prédio desabando**: um prédio fraturado cuja cola não aguenta o próprio peso; os andares descem e um anel de poeira se espalha pelo chão.
- **O mar se abre**: duas paredes invisíveis saem do meio de uma piscina e empurram a água para os lados, abrindo um corredor seco; com spray, espuma e bolhas (whitewater na GPU) e o shader de espuma.
- **Coluna de fogo**: um jato de fogo de 9 m com a frente turbulenta e a Luz do fogo.
- **Barco no oceano**: o oceano até o horizonte e um barco que o atravessa deixando o rastro.
- Explosão com destroços e Prédio desabando são as versões desta fase: a fratura por material, a fratura no impacto e os detritos e a poeira automáticos da destruição vêm depois e vão completar essas duas receitas.
@see smoke liquids ocean destruction

## Nodes de geometria (Geometry Nodes) {#geometry-nodes}
@tags geometry nodes nodes de geometria procedural modificador grupo de nodes arvore entrada saida
Modelagem procedural por nodes, como os Geometry Nodes do Blender: um grupo de nodes do tipo Geometria recebe a malha do objeto e devolve outra.
- O modificador Geometry Nodes (Propriedades > Modificadores > Adicionar > Gerar) avalia um grupo. Novo cria um grupo com a Entrada do grupo ligada à Saída do grupo: a malha passa como veio. Duplicar faz uma cópia só para este modificador; o seletor troca de grupo (o número entre parênteses diz quantos modificadores usam o grupo). Editar nodes abre o editor.
- O editor Nodes de geometria (menu de editores, grupo Nodes; Shift+F3 a partir do Editor de shader) mostra o grupo do modificador ativo do objeto ativo. Sem modificador, Novo adiciona um com um grupo novo.
- A geometria corre pelos sockets verde-água e só liga em outro socket de geometria. Sem nada ligado à Saída do grupo, o resultado é uma malha vazia; um problema na árvore deixa a malha passar e o painel do modificador diz o motivo.
- Os grupos ficam no arquivo .tlend (e no desfazer) mesmo sem nenhum modificador usando; apagar um grupo deixa os modificadores dele vazios.
- A geometria que corre pela árvore tem componentes: malha, curvas, nuvem de pontos, instâncias e volume. Cada um tem atributos com nome nos seus domínios (ponto, aresta, face e canto da face na malha; ponto e spline nas curvas; ponto na nuvem; instância nas instâncias), dos tipos Float, Inteiro, Booleano, Vetor e Cor. Lido em outro domínio, o valor é a média dos vizinhos (um booleano liga uma face ou aresta só quando todos os seus pontos estão ligados, e um ponto quando qualquer face dele está). Na saída tudo vira uma malha: instâncias realizadas, curvas como arestas soltas, pontos como vértices soltos, e os atributos de ponto, canto e face vão para a malha (os de aresta não).
- Assar (no painel do modificador) guarda o resultado inteiro, com todos os componentes e atributos, no arquivo .tlend: a árvore deixa de ser avaliada até você clicar em Apagar o bake.
- Planilha (menu de editores, grupo Dados): os valores da geometria avaliada do objeto ativo, como a Spreadsheet do Blender. À esquerda os componentes e domínios com quantos elementos cada um tem; à direita a tabela com o índice, a posição e cada atributo do domínio escolhido. Mostra o que o último modificador Geometry Nodes do objeto deu (ou o Visualizador, quando ligado); sem ele, a malha avaliada.
- Prévia por node: Ctrl+Shift+clique num node do editor Nodes de geometria liga a saída de geometria dele num node Visualizador; a viewport e a Planilha passam a mostrar aquela geometria (o render continua com a Saída do grupo). Ctrl+Shift+clique em outro node troca a prévia; no próprio Visualizador, liga e desliga.
- Campos: Posição, Índice, Normal e Atributo com nome (e Matemática, Matemática vetorial, Textura de ruído, Combinar XYZ, Separar XYZ e Valor, os mesmos nodes do Editor de shader) são funções avaliadas em cada elemento da geometria que as lê. Definir posição move os pontos por um campo; Guardar atributo com nome guarda um campo como atributo (que o node Atributo dos materiais lê pelo nome). A Textura de ruído sem nada no Vetor usa a posição. Os campos rodam em paralelo em todos os núcleos.
- Avaliação preguiçosa: só roda o node que a saída (ou o Visualizador) pede; cada node de geometria guarda o resultado com um hash de tudo de que depende, e uma mudança recalcula só o que vem depois dela.
- Wrangle (expressão): um node que roda uma expressão curta em cada ponto (ou aresta, face, canto, spline, instância), como @P.z += noise(@P * 4) - 0.5. Lê e escreve @P e atributos (@nome), lê @N, @index, @count e as entradas A, B e V; a expressão é compilada e roda em blocos por todos os núcleos (1 milhão de pontos com ruído em dezenas de milissegundos). Um erro diz a coluna no painel do modificador.
- Primitivas: Grade, Cubo, Esfera UV, Icoesfera, Cilindro, Cone, Linha de malha, Círculo de malha, Linha de curva e Círculo de curva fazem geometria do nada (o Cone fica com a base em z = 0, como no Blender). Curva para malha varre um perfil ao longo das curvas; Extrudar malha (vértices, arestas, faces uma a uma ou em regiões, com os campos Topo e Lado), Subdividir malha, Superfície de subdivisão e Booleano de malha mudam a malha.
- Instâncias e pontos: Instanciar nos pontos põe uma geometria em cada ponto (rotação e escala por ponto, sem copiar a geometria); Realizar instâncias troca as instâncias por cópias de verdade; Distribuir pontos nas faces espalha pontos ao acaso pela Densidade (a mesma Semente dá os mesmos pontos).
- Chave escolhe entre dois valores (números e vetores por elemento; geometria, avaliando só a escolhida). Capturar atributo guarda o valor de um campo na geometria para ler depois, mesmo que ela mude.
- Zona de repetição (Entrada e Saída da repetição, que entram juntas pelo menu Adicionar): os nodes entre as duas rodam Iterações vezes, a geometria de uma volta entrando na seguinte; a saída Iteração conta as voltas.
- Zona de simulação (Entrada e Saída da simulação): o estado passa de um quadro para o próximo, a partir do quadro inicial da cena (Tempo delta: o tempo entre os quadros). Os quadros calculados ficam guardados e aparecem na aba Simulação, em Simulações da cena; Limpar caches (ou mudar a árvore) recomeça do primeiro quadro, e Pular deixa o estado como estava.
- Dez grafos de referência (tools/geonodes_ref.py) foram montados no Blender 5.3 e no Tlender: as contagens, a caixa, o centro, a área, o volume e um atributo guardado dão o mesmo resultado.
- Arquivos .blend: Importar .blend lê os grupos de nodes de geometria dos modificadores Geometry Nodes (os nodes que o Tlender tem, com valores, propriedades, ligações e zonas); um node sem equivalente fica de fora e aparece no relatório da importação pelo nome. Exportar .blend (Blender 5.3) grava os grupos e os modificadores; o Wrangle, que é só do Tlender, fica de fora com aviso. Os dez grafos de referência fazem a volta inteira: feitos no Blender, importados, exportados de novo e abertos no Blender dão os mesmos números.
@see modifiers

## Renderizar pela linha de comando {#command-line}
@tags linha de comando render sem janela fila batch terminal exportar bake simulacao --render --bake --queue --export automatizar
O Tlender renderiza e exporta sem abrir a janela, por um terminal ou por um arquivo .bat:
- tlender.exe --render cena.tlend renderiza o quadro atual da cena no caminho de saída dela (painel Saída).
- --frame 12 escolhe um quadro; --frames 1-48 um intervalo; --anim o intervalo da cena.
- --output "//saida/plano_####" troca o caminho de saída (// é a pasta do arquivo; # vira o número do quadro). --samples e --percent trocam as amostras e a porcentagem da resolução. --device cpu ou gpu troca o dispositivo.
- --keep pula os quadros que já têm arquivo; --overwrite refaz. Sem nenhum dos dois vale a opção Sobrescrever da cena.
- tlender.exe --bake cena.tlend faz o bake das simulações que gravam .tlsim (tecidos, corpos macios e cordas), cada quadro no arquivo assim que termina. --sim CLOTH escolhe um tipo (CLOTH, SOFTBODY, ROPE; os outros tipos, como SMOKE, LIQUID ou RIGID, só entram quando pedidos por --sim e gravam no formato próprio); --name "Pano > Cloth" escolhe uma simulação pelo nome que aparece em Física > Simulações da cena; --free apaga os bakes em vez de fazer. Interrompido, rodar o mesmo comando de novo continua do último quadro inteiro.
- tlender.exe --queue fila.txt roda vários trabalhos, um por linha (--render ou --bake), com as mesmas opções. Os quadros renderizados ficam anotados em fila.txt.feito e os quadros simulados ficam nos .tlsim: se a fila for interrompida, rodar o mesmo comando de novo continua de onde parou.
- tlender.exe --export cena.tlend saida.glb exporta a cena (.glb .gltf .fbx .obj .ply .stl .usd .usda .usdc .abc).
- --log arquivo.txt grava o andamento num arquivo. O programa termina com 0 quando deu certo, 1 quando algo falhou, 2 quando a linha de comando está errada e 3 quando parou antes do fim.
- A saída tem que ser uma imagem por quadro (não um vídeo), e o Denoiser da cena não é aplicado por aqui.
@see shortcuts text-editor sim-bakes

## IA pelo MCP (Claude Code, Claude Desktop) {#mcp}
@tags ia inteligencia artificial mcp model context protocol claude assistente servidor token api referencia automatizar chat agente
O Tlender pode ser usado por um programa de IA (Claude Code, Claude Desktop, um editor de código com IA) pelo MCP, o Model Context Protocol: a IA lê a cena, cria e edita objetos, materiais, modificadores e keys, roda operadores, renderiza e olha a vista.
- Ligue em Preferências > IA > Ligar o servidor MCP. Ele fica desligado até você ligar, escuta só neste computador (127.0.0.1, porta 47823) e pede um token em todo pedido.
- A IA pode: Só ler a cena (o padrão) ou Ler e editar. Cada ação da IA vira um passo do desfazer chamado "AI: ...", então Ctrl+Z desfaz o que ela fez. As edições só acontecem no Modo Objeto.
- Modelagem pela IA: ela cria malhas por vértices e faces, extruda, insere, chanfra e corta, desdobra os UVs, muda a cor, a força e o céu do Mundo e fotografa o próprio trabalho de vários ângulos para conferir, com um passo do desfazer por ação. O Mundo da IA não abre arquivos: para um HDRI, carregue a imagem na cena primeiro. Uma predefinição de céu também muda a exposição, e o desfazer não devolve a exposição nem o fundo transparente.
- Permitir scripts Python libera a ferramenta run_python (código Python dentro do Tlender): só ligue se confiar no programa de IA.
- Claude Code: em Ligar a um cliente de IA, Copiar comando do Claude Code e cole num terminal (claude mcp add --transport http tlender http://127.0.0.1:47823/mcp --header "Authorization: Bearer <token>").
- Claude Desktop e outros que só abrem um programa: Copiar configuração (stdio) e cole no arquivo de configuração do cliente. O tlender_mcp.exe, ao lado do Tlender, liga o cliente ao servidor e lê a porta e o token das preferências.
- Aceitar conexões da rede local deixa outro aparelho da sua rede se conectar (sempre com o token). Gerar novo token invalida o anterior.
- A referência da API (operadores com argumentos, ações do teclado, caminhos de dados, nodes com as entradas, modificadores com as configurações, formatos e exemplos) sai do próprio programa: a IA procura pela ferramenta search_api antes de agir. Gravar a referência da API grava tlender_api.md e tlender_api.json; pela linha de comando, tlender.exe --api-reference pasta.
- O que a IA fez aparece no registro da seção (e em mcp_log.txt na pasta de configuração, se marcado).
@see command-line text-editor

## Atalhos de teclado {#shortcuts}
@tags atalhos teclas keymap lista todos
Todos os atalhos do programa, do seu mapa de teclas atual (mude em Preferências > Mapa de teclas). A pesquisa do manual também encontra atalhos por nome ou tecla.
@keymap ALL

## O formato .tlend {#file-format}
@tags arquivo formato versao tlend
O .tlend é um arquivo de texto com a cena inteira: objetos, malhas (com UVs, seams e grupos de vértices), materiais e nodes, armatures, actions, camadas de animação, AnimGraphs, marcadores, propriedades customizadas, drivers, restrições de objeto e ajustes de render. A versão atual é a 14; arquivos das versões 1 a 13 abrem normalmente (keyframes antigos viram actions).
@see files

## Dicas de desempenho {#tips}
@tags lento rapido desempenho performance gpu
- A primeira renderização de um tipo de material na GPU compila o kernel; depois fica em cache.
- Na viewport renderizada, mover a câmera é barato; mover objetos recomeça o render.
- Pesos automáticos em malhas grandes rodam em segundo plano: continue trabalhando.
- Rig pesado: deixe o skinning na GPU ligado, rode Verificar rig antes de entregar e use Malha reduzida ou Só os ossos na vista enquanto anima.
- O Render X é bem mais rápido em interiores (luz indireta); o Ray Tracing é a referência sem viés.
- Use a prévia em degraus e o intervalo de prévia para revisar blocking sem esperar a cena toda.
@see render-engines rendered-viewport rig-performance

## O que ainda falta {#limitations}
@tags falta limitacoes futuro
Alguns recursos do Blender ainda não existem: NLA, drivers, retarget entre rigs, Spline IK e restrições de objeto, subsurface (vira difuso), JPEG/EXR, importar .blend e modificadores além do Armature. O Tlender cresce a cada versão.
