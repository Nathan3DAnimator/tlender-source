# Tlender Mobile 0.14
@date 2026-11-19
@summary Mocap com vídeos de verdade: o que não aparece no vídeo fica parado em vez de se debater, e o rosto ganhou uma prévia 3D e a malha sobre o vídeo.

Estas são as notas da versão 0.14 do Tlender Mobile: correções do mocap por vídeo feitas com gravações reais de webcam.

## O que não aparece no vídeo fica parado {#mocap-presence}
@kind correcao
Numa webcam que mostra só o tronco, as pernas (e às vezes um braço) ficam fora do quadro, e as redes neurais inventavam
essas partes na borda da imagem: o esqueleto se debatia. Agora cada parte só segue o vídeo enquanto aparece de verdade.
Uma parte que nunca aparece fica em T-pose (pernas retas, pé no chão). Se sai por pouco tempo (até 2 s), fica na última
pose vista (ou, antes de aparecer, na primeira). Se sai por mais tempo, volta suave para a T-pose. Em Rastrear > Ajuste
fino > "Partes fora do quadro" dá para escolher sempre segurar a pose vista ou sempre a T-pose.

## Vídeo de tronco e braços reconhecido {#mocap-role}
@kind correcao
Um vídeo de webcam com o rosto grande e os braços em ação era tratado como "só rosto", e o corpo nem era rastreado.
Agora ele vira "Os dois": corpo e rosto.

## Prévia 3D do rosto {#mocap-face-preview}
@kind novo
O passo Rastrear mostra uma cabeça 3D com as 52 expressões ARKit animadas pelo que foi rastreado, girando como a cabeça
do vídeo ("Cabeça parada" desliga o giro). "Malha no vídeo" desenha os olhos, as íris, as sobrancelhas, os lábios e o
contorno do rosto sobre o vídeo, para ver na hora se o rastreio encaixou. No vídeo só de rosto a prévia aparece grande.

## Linhas do corpo mais honestas {#mocap-overlay}
@kind melhoria
Sobre o vídeo, as linhas do corpo que não contam como vistas (pontos que a rede adivinhou fora do quadro) ficam
apagadas, e num vídeo só de rosto não aparecem.
