# Tlender 0.11
@date 2026-10-29
@summary Tempestades com raios, chuva e neve que acompanham tudo, tracking em segundo plano, multidões completas, Tempo real em ~1 s por quadro e rigs do Blender como no Blender.

Estas são as notas da versão 0.11. Cada item diz o que mudou e, nas otimizações, os números de antes e de agora.

## Tempestades e raios no World {#storm}
@kind novo
O World ganhou tempestades de verdade: cumulonimbos com base reta e escura, torres definidas, bigorna espalhada pelo
vento de cima, topo saliente, nuvem prateleira, mammatus e cortinas de chuva ao longe. Elas funcionam de dia e de noite e
andam com o vento, que agora tem rajadas e muda com a altura.
- Raios realistas, aleatórios ou marcados num quadro: o canal ramificado desce como líder escalonado e pisca com os
  retornos, ou fica dentro da nuvem, só com o clarão.
- Os raios iluminam as nuvens e a cena de verdade nos três renderizadores, com as sombras na direção do raio.
- Você controla tudo: frequência, semente, área, ramificação, duração, retornos, brilho nas nuvens e na cena.
- O painel World ficou em seções (Céu, Nuvens, Vento, Tempestade, Raios, Chuva) com predefinições de clima: Céu limpo,
  Tempestade de dia, à noite e ao pôr do sol, Supercélula ao longe e Linha de tempestade.

## Céu: horizonte corrigido {#sky-edge}
@kind correcao
A faixa borrada de nuvens no horizonte, nas bordas do mundo, durante a reprodução foi corrigida. O céu nublado ganhou
relevo na base.

## Chuva e neve que acompanham tudo {#rain-snow}
@kind novo
- Um personagem animado na chuva leva as gotas e a água no mesmo quadro. Antes elas ficavam para trás e demoravam a
  ressincronizar.
- Quem sai de baixo de um abrigo continua molhado, pinga e seca aos poucos, com secagem e porosidade por objeto e
  conforme a densidade da chuva.
- As gotas grudam no objeto, escorrem com a gravidade e com a inércia do movimento e caem quando se soltam.
- Os respingos tomam a forma da superfície e o ângulo da gota.
- Nodes novos: **Shader molhado** (vai no fim da cadeia de shaders, com saída da máscara) e **Shader com neve**.
- A chuva segue os campos de força.
- Neve: flocos que oscilam, vento, acúmulo nas superfícies e as predefinições Neve fraca, Neve e Nevasca.

## Motion tracking em segundo plano {#tracking}
@kind melhoria
O Tudo automático, o rastreamento, a solução da câmera e a reconstrução da cena rodam em segundo plano. O programa
continua livre, o progresso aparece no cabeçalho e dá para cancelar.
- A reconstrução da cena ficou bem mais fiel: mapas de profundidade densos, uma malha completa com os buracos pequenos
  fechados e as cores do vídeo (três vezes mais superfície). Qualidade de Rascunho a Máxima em Cena > Reconstrução.
- A focal desconhecida também é achada em vídeos de celular em pé.

## Tracking: câmera, fundo e orientação corrigidos {#tracking-fix}
@kind correcao
- A câmera não fica mais parada no começo do clipe quando as boas trilhas só começam no meio. O solver resolve o clipe
  inteiro, e os quadros que não dá para resolver aparecem em Resolver com o motivo.
- A filmagem no fundo da câmera bate com o 3D: sem a distorção da lente e no quadro certo.
- Na vista Renderizada, em qualquer motor, o fundo fica nítido, sem passar pelo DLSS/TSR nem pelo denoiser.
- A cena montada fica de pé como no Blender: chão no plano XY, Z para cima e a câmera olhando para a frente.

## Multidões completas {#crowd}
@kind novo
- Navmesh com campos de fluxo: os agentes chegam a um ou vários alvos contornando paredes, labirintos e morros, evitando
  ou proibindo áreas.
- Desvio ORCA (RVO2) entre os agentes.
- IK dos pés: os pés pisam em rampas e degraus e o quadril abaixa.
- Cores por material que variam por agente (tons de pele, cabelo, paletas) na viewport e em todos os renderizadores.
- Sombras no modo Sólido, LOD de malha e impostores para dezenas de milhares de agentes com a viewport fluida.
- Bake em disco (abre sem simular) e exportação da multidão em Alembic e USD.
- A multidão agora anda na viewport do Tempo real.

## Tempo real em ~1 s por quadro {#realtime}
@kind desempenho
O F12 e cada quadro do Ctrl+F12 no Tempo real levam cerca de 1 segundo, com o ajuste novo **Tempo do render final** (1 s
por padrão; 0 = sem limite). O render ajusta sozinho a resolução interna e o número de quadros ao tempo, reaproveita a
cena e o cache de luz entre os quadros da animação e grava os arquivos em segundo plano.

| Tempo real | Antes | Agora |
|---|---|---|
| F12 e cada quadro do Ctrl+F12 | 8 a 13 s | ~1 s |

## DLSS sem pontos brancos {#dlss}
@kind correcao
O DLSS Ray Reconstruction na viewport do Tempo real não mostra mais os pontos brancos e coloridos (vaga-lumes): cerca de
85% menos com a câmera parada e 65% menos andando.

## Rigs do Blender como no Blender {#blend-rigs}
@kind melhoria
- Drivers com Generator (o switch IK/FK do Rigify), os modos de herança dos ossos (escala, Hinge, Localização local,
  Parentesco relativo), ordens de Euler e modos de mistura das restrições.
- Stretch To exato e Preserve Volume (dual quaternions, também na GPU): rigs que explodiam ao importar ficam certas.
- Rigs do Rigify e do Auto Rig Pro batem com o Blender a menos de 0,3 mm.
- Shape keys funcionam em malhas com Mirror ou Subdivision antes do Armature, com drivers e animação.

| Personagem com rig importado do Blender | Antes | Agora |
|---|---|---|
| Avaliação por quadro | 47 ms | 15 ms |

## Simulação do osso: VRM e colisão {#bone-sim}
@kind melhoria
- Spring bones do **VRM**: abrir um .vrm (ou glTF com VRMC_springBone, VRM 1.0 e 0.x) traz cabelos, roupas e acessórios
  com a Simulação do osso pronta e os colisores do corpo. A simulação volta para o glTF/VRM ao exportar.
- A mola (jiggle) colide com o osso inteiro, não só com a ponta.
- Depois do bake as restrições dos ossos não se somam mais por cima das keys.
- Selecionar ossos na vista é um passo de desfazer, como no Blender: desfazer o bake não troca mais o osso ativo.

## Campos numéricos como no Blender {#limits}
@kind melhoria
O slider e o arraste vão até o limite de sempre, mas digitando (ou com uma conta, ou colando) você passa dele: 200000
amostras, resolução de 250 %, 10 níveis de subdivisão. Só continuam os limites que não fazem sentido passar (contagem
negativa, raio negativo, fatores de 0 a 1). Os valores além do slider são salvos e abertos de novo.

## Travamento da GPU com a chuva confirmado corrigido {#device-lost}
@kind correcao
O travamento da placa de vídeo (VK_ERROR_DEVICE_LOST) ao ligar a chuva com um personagem animado, relatado nas versões
0.08 e 0.09, não acontece mais.
