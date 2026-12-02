# Tlender 0.31
@date 2026-11-20
@summary Mocap nos seus personagens: o Aplicar prepara qualquer rig humano sozinho, o personagem fica firme (sem tremer nem andar pelo mundo), o rosto de rigs Auto-Rig Pro vai pelos controles, a língua é detectada e o polish ganha uma camada própria. Também: sem giros do corpo, rastreio 3 vezes mais rápido, conferir com o Claude e duas câmeras (webcam e celular). Depois da beta: pés no chão sem pulos, pernas fora do quadro que não puxam mais e (no PC) o corpo pelo FlowHMR.

Estas são as notas da versão 0.31: o mocap por vídeo aplicado num personagem de verdade (um rig Auto-Rig Pro), corrigido onde ele quebrava.

## Aplicar em qualquer personagem {#mocap-any-rig}
@kind melhoria
Um personagem recém-importado (um .blend com Auto-Rig Pro, por exemplo) já aparece no passo Aplicar como "rig humano"
e é preparado na hora de aplicar, sem precisar passar antes por Pose > Preparar personagem.

## Personagem firme {#mocap-steady}
@kind correcao
Com uma câmera só, o quadril do personagem andava dezenas de metros parado em pé e o corpo tremia de quadro para quadro.
Agora o lugar no chão só segue o vídeo quando o quadril e uma perna aparecem, e um filtro sem atraso tira o tremor e os
saltos de um quadro, mantendo os gestos (cerca de 8 vezes menos tremor). A coluna não dobra mais para alcançar as mãos
do vídeo, e quando o rosto aparece, a cabeça segue o rastreio do rosto.

## Rosto em rigs Auto-Rig Pro {#mocap-arp-face}
@kind correcao
O rosto ia para os ossos por um ajuste de pontos que entortava a boca e franzia as sobrancelhas em rigs Auto-Rig Pro.
Agora as 52 expressões vão direto para os controles do rosto (maxila, lábios, cantos da boca, pálpebras, sobrancelhas,
bochechas, olhos e língua), e aplicar o rosto leva cerca de 1 segundo.

## Língua {#mocap-tongue}
@kind novo
O mocap do rosto passa a detectar a língua para fora (tongueOut) pela imagem da boca e a leva aos ossos da língua do
personagem. É aproximado: funciona melhor com a boca aberta e boa luz.

## Duas camadas para o polish {#mocap-layers}
@kind novo
O Aplicar cria a camada do mocap (a base, editável: crie ou apague chaves nela) e, por cima, uma camada de ajustes vazia e
já ativa, para mudar poses sem estragar o mocap. A base pode ter menos chaves (só onde o movimento pede, sem o tremor do
vídeo), o que facilita editar.

## Sem giros do corpo {#mocap-no-spin}
@kind correcao
Com uma câmera só, o personagem às vezes dava uma volta inteira com o corpo ou torcia o tronco por alguns quadros
(principalmente quando o ator chegava perto da câmera e só o rosto e os ombros apareciam). Agora esses giros que vêm e
vão são desfeitos, a coluna dobra como uma coluna de verdade e os braços não estalam mais entre um quadro e outro do
vídeo. Uma perna que aparece no meio da imagem (sentado na cadeira com a perna levantada, por exemplo) passa a ser
seguida.

## Rastreio 3 vezes mais rápido {#mocap-faster}
@kind melhoria
O rosto é rastreado ao mesmo tempo que o corpo, lendo o vídeo uma vez só, e a busca do rosto nos quadros em que ele
some ficou leve: um vídeo de 35 segundos que levava cerca de 1 minuto e meio agora sai em cerca de 30 segundos. Vídeos
4K leem mais de duas vezes mais rápido.

## Conferir com o Claude {#mocap-claude}
@kind novo
No passo Rastrear, com uma câmera, a opção **Conferir com o Claude** envia até 96 quadros reduzidos do vídeo ao Claude
(Anthropic), que diz para onde o ator está virado e quais partes do corpo aparecem. O mocap usa isso para não virar o
personagem de costas e para não inventar membros fora do quadro. Precisa de internet e da sua chave da API do Claude
(o campo aparece na aba; é cobrado na sua conta da Anthropic).

## Duas câmeras: webcam e celular {#mocap-two-cams}
@kind correcao
Vídeos de celular gravados em pé (retrato) chegavam deitados; agora entram na posição certa. Duas câmeras sem som
útil (o microfone da webcam desligado) sincronizam pelo movimento do ator, a calibração funciona mesmo quando uma
das câmeras não mostra os pés, e uma perna vista por uma câmera só segue essa câmera em vez de ficar solta.

## Pés no chão sem pulos {#mocap-feet}
@kind melhoria
A limpeza do mocap usa agora as ideias de contato do RGBMocap, cada uma medida antes de entrar: a altura do quadril
segue uma curva suave que põe os pés parados no chão (no teste de uma câmera, o quadril que andava 4,4 m parado em pé
passou a andar 2,8 m), a entrada e a saída de cada pé travado acontecem fora do apoio e sem tranco, e um salto de
verdade (os dois pés no ar) fica como está, sem virar contato.

## Pernas fora do quadro não puxam mais {#mocap-guess}
@kind correcao
Com uma câmera, a rede 3D chuta onde estão os joelhos e os pés mesmo quando eles estão fora da imagem, e esses chutes
puxavam as pernas para qualquer lado. Agora o palpite 3D de um osso só conta quando a rede diz que o vê de verdade.

## Corpo pelo FlowHMR (externo) {#mocap-flowhmr}
@kind novo
O passo Rastrear, com uma câmera, pode usar o FlowHMR: um modelo temporal de corpo inteiro (Apache 2.0) que olha o
vídeo todo de uma vez e treme bem menos que as redes de quadro em quadro. Ele roda fora do Tlender, num ambiente Python
seu com PyTorch e uma placa NVIDIA: o script `tools/flowhmr_setup.ps1` instala o que é público e explica o que precisa
de cadastro (SAM 3D Body e o modelo SMPL-H). Depois é só indicar a pasta em Preferências > IA > FlowHMR e marcar
"Corpo pelo FlowHMR (externo)" na aba Mocap. Leva alguns minutos por vídeo. Só no PC.
