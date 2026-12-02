# Tlender Mobile 0.16
@date 2026-11-20
@summary Retarget para qualquer personagem: o movimento e o rosto do mocap (do FBX do RGB MoCap ou de outro clipe) indo para shape keys ou ossos, com perfis salvos por rig, e o retarget certo em rigs de verdade.

Estas são as notas da versão 0.16 do Tlender Mobile: o movimento de mocap em qualquer personagem.

## Importar o FBX do RGB MoCap {#fbx-rgbmocap}
@kind novo
O FBX exportado pelo RGB MoCap entra com o esqueleto reconhecido e o mapa pronto, o repouso T ou A, o quadro de
referência e o fps certos. A animação do rosto (.txt ARKit ou CSV do Live Link Face) entra pelas shape keys em
Arquivo > Importar.

## Retarget para qualquer personagem {#retarget}
@kind novo
O **Retarget** abre sozinho ao importar um movimento, pelo menu Animação e como editor no menu de editores. Origem e
destino lado a lado com as partes do corpo em silhuetas (verde, amarelo, vermelho), toque para corrigir, prévia igual ao
assado, "No lugar", ajuste por osso e assar em ação ou camada. O **rosto** liga cada uma das 52 expressões a uma shape
key ou a um osso/controle, com "testar" e mapa automático. Os **perfis** guardam corpo, rosto e opções por rig e são
aplicados sozinhos no próximo personagem com o mesmo rig.

## Retarget certo em rigs de verdade {#retarget-rigs}
@kind correcao
A conta do retarget agora é a do RGB MoCap (1,4 cm do resultado dele num personagem Mixamo; antes 13 cm). Rigs que não
funcionavam passam a funcionar: Auto-Rig Pro em FBX, rigs com vestido, rigs de jogo, pernas em IK com polo (o joelho não
pula mais com a perna esticada) e rigs que esticam os membros (passam para FK sozinhos).

## Correções {#fixes}
@kind correcao
- A janela Episódio não fecha mais o app ao abrir a lista de episódios.
- O atualizador consulta as versões por um servidor próprio com cache: o limite de consultas do GitHub não atrapalha mais.
