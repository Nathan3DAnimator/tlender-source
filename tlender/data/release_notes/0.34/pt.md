# Tlender 0.34
@date 2026-11-20
@summary Mocap refeito sobre o RGB MoCap, dentro do Tlender: vários vídeos e ângulos, pessoas, contatos, rosto, boneco 3D e root motion; e um Retarget novo, como editor, para levar corpo e rosto do mocap a qualquer personagem (shape keys ou ossos), com perfis salvos por rig.

Estas são as notas da versão 0.34: o mocap por vídeo refeito sobre o RGB MoCap e o retarget para qualquer personagem.

## O RGB MoCap dentro do Tlender {#mocap-engine}
@kind novo
O código do RGB MoCap (MIT) vem no pacote e usa os runtimes e modelos da sua instalação dele, sem baixar de novo e sem
mudar essa instalação. Em Preferências > IA > Mocap: a instalação achada sozinha, o gestor de modelos (baixar e
importar os que pedem cadastro) e "Instalar motor". Só no PC, com placa NVIDIA.

## A aba Mocap nova {#mocap-tab}
@kind novo
O fluxo do RGB MoCap: abra um ou **vários vídeos** (cada um como "Pessoa nova" ou "Outro ângulo de" outro vídeo, com a
sincronia automática), gire o vídeo se ele estiver de lado ou de cabeça para baixo, escolha o modelo (ExMR, FlowHMR,
GVHMR), ache as pessoas e clique em Reconstruir 3D. A barra mostra a etapa, a porcentagem e o tempo restante. A
correção de contatos tira o deslize dos pés e das mãos (contatos editáveis na linha do tempo); o rosto vai para shape
keys; Exportar gera FBX ou BVH. O resultado entra na cena como a armature do RGB MoCap com um **boneco 3D** do corpo da
pessoa, e **Root motion** escolhe se ele anda pelo mundo ou fica no lugar (na cena e no Exportar).

## Mais fiel {#mocap-quality}
@kind melhoria
"Ajustar à imagem" recoloca o corpo em cada quadro pelos pontos da imagem; com dois ângulos, as câmeras se juntam.
Medido num take de webcam + celular contra as duas câmeras: o erro do corpo no mundo caiu de 13,5 cm (o RGB MoCap) para
9 cm com a webcam e 7,1 cm com os dois ângulos juntos. A prévia do vídeo acompanha a cena em tempo real e mostra os
ossos por cima.

## Importar o FBX do RGB MoCap {#fbx-rgbmocap}
@kind novo
O FBX exportado pelo RGB MoCap entra com o esqueleto reconhecido e o mapa pronto, o repouso T ou A, o quadro de
referência e o fps certos; a animação do rosto (.txt ARKit ou CSV do Live Link Face) entra pelas shape keys.

## Retarget para qualquer personagem {#retarget}
@kind novo
O **Retarget** agora é um editor (no menu de editores, grupo Animação, numa área ou janela solta; também em Window >
Retarget... e no botão da aba Mocap). Origem e destino lado a lado com as partes do corpo em silhuetas (verde, amarelo,
vermelho), clique para corrigir, prévia igual ao assado, "No lugar", ajuste por osso e assar em ação ou camada. O
**rosto** liga cada uma das 52 expressões a uma shape key ou a um osso/controle, com "testar" e mapa automático. Os
**perfis** guardam corpo, rosto e opções por rig e são aplicados sozinhos no próximo personagem com o mesmo rig.

## Retarget certo em rigs de verdade {#retarget-rigs}
@kind correcao
A conta do retarget agora é a do RGB MoCap (1,4 cm do resultado dele num personagem Mixamo; antes 13 cm). Rigs que não
funcionavam passam a funcionar: Auto-Rig Pro em FBX, rigs com vestido, rigs de jogo, rigs que copiam outro rig, pernas
em IK com polo (o joelho não pula mais com a perna esticada) e rigs que esticam os membros (passam para FK sozinhos).

## Correções {#fixes}
@kind correcao
- A janela Episódio não fecha mais o programa ao abrir a lista de episódios.
- O atualizador consulta as versões por um servidor próprio com cache: o limite de consultas do GitHub não atrapalha mais.
- A aba de 6 passos antiga e a ponte "Corpo pelo FlowHMR (externo)" saíram do PC (seguem no Tlender Mobile).
