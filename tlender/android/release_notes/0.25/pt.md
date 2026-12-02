# Tlender Mobile 0.25
@date 2026-11-22
@summary O render do Tempo real sempre na melhor qualidade, o Playblast pelo Tempo real, o play de personagens pesados muito mais rápido, o Sync to Audio no ritmo da cena, a vista da câmera que não troca mais de câmera sozinha e a câmera virtual pelo celular.

Estas são as notas da versão 0.25 do Tlender Mobile: o relatório de bug #166, a sugestão #167 e o foco nos motores de render para animação, as mesmas do Tlender 0.43 do PC.

## Render do Tempo real na melhor qualidade {#render-final}
@kind melhoria
O F12 e o Ctrl+F12 do Tempo real agora renderizam sempre na qualidade máxima: a malha inteira (sem os níveis de detalhe dos
clusters), as imagens inteiras (sem texturas virtuais) e sem limite de tempo por quadro (os quadros do render final inteiros,
a luz indireta em todo pixel e a resolução inteira). Antes o render saía pior que a viewport. Em animações, a malha dos
personagens não pisca mais de um quadro para o outro por causa dos níveis de detalhe. Quem quiser um render rápido ainda pode
escolher um tempo em Render > Tempo real > Tempo do render final.

## Playblast pelo Tempo real {#playblast}
@kind novo
Com a vista em Renderizado e o motor Tempo real, o Playblast grava a imagem do próprio Tempo real (luzes, sombras, reflexos e o
motion blur da cena), em vídeo ou em imagens. Os outros motores continuam pela Prévia do material.

## Câmera virtual pelo celular {#vcam}
@kind novo
O celular com o Tlender Mobile controla a câmera que está filmando a cena do PC, como a câmera virtual da Unreal: girar o
aparelho gira a câmera, os joysticks na tela andam, sobem e giram, e a barra muda o zoom. A imagem da câmera aparece no
celular, atrás dos controles. Ela segue os cortes de câmera do Ctrl+B (ou uma câmera escolhida), grava keys durante o play
e o Esc devolve tudo como estava. Com o ARCore do Google o celular também manda a posição: andar com ele anda com a câmera.
Os controles, os tamanhos, o que cada joystick faz e botões a mais (foco, abertura, desfoque, quadro a quadro, próxima
câmera) ficam em Preferências > Câmera virtual. No PC: Janela > Câmera virtual (celular) > Esperar o celular; no celular:
Janela > Câmera virtual (celular) > Controlar a câmera do PC.

## Play muito mais rápido em personagens pesados {#play}
@kind desempenho
Numa cena de personagem com roupas subdivididas, cabelo, muitos materiais e mocap, o play foi de 36 para mais de 300 quadros
por segundo na tela, sem as travadinhas: as normais suaves usam todos os núcleos, o índice de cada material não é mais
refeito a cada quadro e os vídeos que ficaram na lista de imagens (sem nenhum material usando) não são mais lidos durante o
play.

## Sync to Audio no ritmo da cena {#sync}
@kind correcao
Com a reprodução em "Sincronizar com o áudio", a timeline anda no FPS da cena mesmo quando o programa desenha menos quadros
por segundo: os quadros são pulados, como no Blender. Antes, com som na cena e o programa lento, o som era puxado de volta a
cada quadro e o play ficava mais lento. "Reproduzir todos os quadros" vem da cena (uma escolha feita em outro arquivo não fica
valendo).

## Sliders e campos numéricos sem tremer {#sliders}
@kind correcao
Arrastar um slider ou um campo numérico fazia o valor tremer e voltar, e às vezes andar o dobro do que o mouse andou
(principalmente agora que a tela passa de 300 quadros por segundo). O arraste agora lê o cursor do próprio sistema a cada
quadro e o valor acompanha o mouse exatamente.

## Desfoque da vista com MSAA {#dof-msaa}
@kind correcao
Com o antisserrilhado da janela ligado (MSAA 4x), ligar o desfoque da câmera na viewport podia derrubar a placa de vídeo e
fechar o programa. Agora o desfoque funciona com qualquer MSAA.

## A vista da câmera não troca de câmera {#camera}
@kind correcao
Com duas câmeras na cena, adicionar ou mover um objeto vendo pela câmera trocava a vista para a outra câmera (relatório #166).
A cena agora guarda a câmera dela, como o Blender: Exibir > Câmeras > Câmera ativa com uma câmera selecionada e o novo Definir objeto ativo
como câmera (no mesmo menu) escolhem a câmera, e selecionar ou adicionar outros objetos não muda mais nada.

## O app não fecha ao ser reaberto pelo Android {#reabrir}
@kind correcao
Logo depois de atualizar, ou quando o Android recriava a tela do app por uma mudança no sistema, o Tlender Mobile podia
iniciar duas vezes ao mesmo tempo e fechar sozinho (relatório #170). Agora ele percebe isso e reabre limpo, uma vez só.

## Arquivos salvos nesta versão {#formato}
@kind melhoria
Os .tlend salvos na 0.25 guardam a câmera da cena e não abrem nas versões anteriores do Tlender Mobile. Os arquivos antigos continuam
abrindo.
