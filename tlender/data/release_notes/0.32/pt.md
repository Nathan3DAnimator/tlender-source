# Tlender 0.32
@date 2026-11-20
@summary Mocap com o RGB MoCap como motor: a aba Mocap roda o FlowHMR ou o ExMR de uma instalação do RGB MoCap e o Tlender recoloca o corpo em cada quadro pela imagem, com o lugar do corpo cerca de 40% mais certo que o RGB MoCap com o mesmo modelo.

Estas são as notas da versão 0.32: o mocap de uma câmera com modelos temporais de corpo inteiro.

## O RGB MoCap como motor {#mocap-rgbmocap}
@kind novo
Se você tem o RGB MoCap instalado (com os modelos baixados no Model Manager dele), indique a pasta dele em
Preferências > IA > FlowHMR. No passo Rastrear da aba Mocap, com uma câmera, marque "Corpo pelo FlowHMR (externo)" e
escolha o modelo temporal: FlowHMR ou ExMR. A aba roda o modelo pela instalação dele, com câmera parada e, se quiser, a
correção de contatos dele ("Pós-processar"). Na primeira vez um vídeo de 30 segundos leva alguns minutos; nas seguintes,
menos de um. Só no PC, com placa NVIDIA.

## Corpo recolocado pela imagem {#mocap-fit-picture}
@kind melhoria
Os modelos temporais acertam a pose, mas o lugar e o giro do corpo no mundo derivam ao longo do vídeo. Com "Ajustar à
imagem" (ligado), o Tlender acha a câmera pelos pontos do corpo na imagem e recoloca o corpo em cada quadro, mantendo a
pose do modelo. Medido num vídeo de webcam contra a captura de duas câmeras: o erro do corpo no mundo caiu de 16 cm
(FlowHMR do RGB MoCap) para 9 cm, e de 14 cm (ExMR) para 10 cm, sem tremer mais.
