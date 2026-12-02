# Tlender Mobile 0.29
@date 2026-11-25
@summary Recorte inteligente por pins, sem tela verde, com mapas PBR e plano físico na câmera; tracking como o do RealScan.

Estas são as notas da versão 0.29 do Tlender Mobile, as mesmas do Tlender 0.48 do PC. No celular o recorte e os mapas PBR usam o caminho próprio (o SAM, o ViTMatte, o MoGe-2 e o Marigold ficam só no PC).

## Recorte inteligente por pins {#key}
@kind novo
A rotoscopia agora separa uma pessoa ou um objeto do fundo, principalmente sem tela verde ou azul. Clique com círculos
(pins) no que fica e no que sai; o SAM 2.1 faz a máscara e segue o objeto pelo vídeo, e o ViTMatte refina a borda, o
cabelo e as partes finas. Cada pin pode ser movido, apagado ou trocado de lado, e a máscara responde na hora. Os
modelos são baixados uma vez pelo próprio Tlender (com a licença e a soma de cada um conferidas); sem eles, um caminho
próprio faz o recorte. O recorte sai em PNG de 16 bits ou EXR.

| Teste sintético | Antes | Agora |
|---|---|---|
| Erro no cabelo (SAD) | 14,9 | 2,5 |
| Erro na borda (SAD) | 1,9 | 0,45 |

## Borda limpa no vídeo {#borda}
@kind melhoria
A cor da borda sai sem a cor do fundo (no cabelo, o erro de cor caiu de 0,015 para 0,002), com despill e a ajuda da
tela verde ou azul quando ela existe. O recorte fica estável de um quadro para o outro.

## O recorte na cena 3D {#plano}
@kind novo
**Recorte → plano na câmera** põe o recorte como um plano físico na frente da câmera do tracking: a luz e as sombras do
3D caem nele. Áreas desenhadas presas na cena (por exemplo o chão) ficam visíveis junto e acompanham o movimento da
câmera.

## Mapas PBR do recorte {#pbr}
@kind novo
Do recorte saem Albedo, Normal, Roughness e Metal, e um material pronto para a luz 3D. A normal usa o MoGe-2; o albedo
e a rugosidade usam o Marigold, convertido na sua máquina na primeira vez (o metálico dele é opcional). Sem os modelos,
um caminho próprio gera os mapas.

## Tracking como o do RealScan {#tracking}
@kind melhoria
O solve da câmera agora corrige o rolling shutter e a lente completa (com p1 e p2) e dá o mesmo resultado a cada
rodada. Numa tomada do Galaxy S23 a focal bate com a do RealScan a 0,08%. O rastreio ficou cerca de 100 vezes mais
rápido (um corredor em 4K: de 81 min para 50 s), e há um modo denso opcional, com milhares de pontos.

## Qualidade do tracking {#qualidade}
@kind novo
Um gráfico mostra o erro de cada quadro; dá para excluir um trecho, excluir os pontos acima de um erro e ver os pontos
coloridos pelo erro. Uma câmera parada (tripé) ganha aviso: a focal não pode ser medida.

## Tomadas com o ARCore {#arcore}
@kind novo
O Tlender Mobile grava a tomada com o ARCore (pose, lente, planos, profundidade e luz), no formato do RealScan, e envia
ao PC pelo Wi-Fi (só na rede local, recebimento com limites de tamanho). No PC a tomada vira câmera, chão, malha de
referência e luz da cena.

## Correções {#correcoes}
@kind correcao
Uma máscara que saía pela lateral do quadro desenhava a borda errada. Um .blend com um fio de cabelo inválido fechava o
Tlender ao abrir.
