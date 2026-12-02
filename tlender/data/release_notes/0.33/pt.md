# Tlender 0.33
@date 2026-11-20
@summary Mocap refeito sobre o RGB MoCap: o código dele vive dentro do Tlender e a aba Mocap é o fluxo dele (ExMR, FlowHMR, GVHMR, várias pessoas, contatos, rosto, exportar), com o corpo ajustado à imagem. Também: importar o FBX do RGB MoCap e uma janela Retarget para passar o movimento para qualquer personagem.

Estas são as notas da versão 0.33: o mocap por vídeo refeito em cima do RGB MoCap e o retarget para qualquer personagem.

## O RGB MoCap dentro do Tlender {#mocap-engine}
@kind novo
O código do RGB MoCap (MIT) vem no pacote do Tlender. Ele usa os runtimes e os modelos da sua instalação do RGB MoCap,
sem baixar nada de novo e sem mudar essa instalação: o Tlender monta uma pasta do motor ao lado dela. Em Preferências >
IA > Mocap a instalação é achada sozinha; lá ficam o estado, o gestor de modelos (baixar, importar os que pedem
cadastro) e "Instalar motor" para quem ainda não tem o RGB MoCap. Só no PC, com placa NVIDIA.

## A aba Mocap nova {#mocap-tab}
@kind novo
O mesmo fluxo do RGB MoCap: abra um vídeo, escolha o trecho e o modelo (ExMR, FlowHMR ou GVHMR, com as opções de cada
um), ache as pessoas (uma ou várias, marcando quem entra) e clique em Reconstruir 3D. A correção de contatos tira o
deslize dos pés e das mãos; os contatos aparecem na linha do tempo e podem ser editados antes de "Aplicar correção". O
rosto pode ser rastreado e vai para as shape keys de uma malha. O resultado entra na cena como a mesma armature do FBX
do RGB MoCap (uma por pessoa), e Exportar gera FBX ou BVH como ele gera.

## Corpo ajustado à imagem {#mocap-fit}
@kind melhoria
"Ajustar à imagem" (ligado) recoloca o corpo em cada quadro pelos pontos do corpo na imagem, mantendo a pose do modelo.
Medido num vídeo de webcam contra a captura de duas câmeras: o erro do corpo no mundo caiu de 13,5 cm (o resultado do
RGB MoCap) para 9 cm. A prévia da câmera desenha os ossos sobre o vídeo, e "Câmera na cena" cria a câmera do vídeo com
ele de fundo.

## Importar o FBX do RGB MoCap {#fbx-rgbmocap}
@kind novo
O FBX exportado pelo RGB MoCap entra com o esqueleto reconhecido e o mapa de personagem pronto, o repouso T ou A, o
quadro de referência e o fps certos. A animação do rosto (.txt ARKit ou CSV do Live Link Face) entra pelas shape keys
em Arquivo > Importar.

## Janela Retarget {#retarget-window}
@kind novo
Arquivo > Importar de um FBX ou BVH de mocap abre a janela Retarget sozinha: a origem e o destino lado a lado, cada parte
do corpo numa silhueta (verde mapeada, amarela duvidosa, vermelha faltando), clique para corrigir, prévia ao vivo igual
ao assado, "No lugar", ajuste por osso e assar em ação nova ou camada, de uma ação ou várias. A conta do retarget agora é
a do RGB MoCap: no mesmo personagem Mixamo fica a 1,4 cm do resultado dele (antes 13 cm).

## Removido {#mocap-old}
@kind melhoria
A aba de 6 passos antiga e a ponte "Corpo pelo FlowHMR (externo)" saíram do PC (a aba antiga segue no Tlender Mobile).
