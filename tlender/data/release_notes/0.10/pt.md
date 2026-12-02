# Tlender 0.10
@date 2026-10-29
@summary Multidões com nodes, simulação por osso, céus e névoa do World consertados, DLSS sem tela preta, chuva mais leve e um aviso de versão nova que não passa despercebido.

Estas são as notas da versão 0.10. Cada item diz o que mudou e, nas otimizações, os números de antes e de agora.

## Multidões: a aba Crowd {#crowd}
@kind novo
Uma aba nova, **Crowd**, monta multidões com nodes. Cada tipo de agente pode ser um personagem com as suas animações ou
um objeto, com pesos e variação de escala, cor e tempo. Os agentes são distribuídos numa área, numa malha ou ao longo de
uma curva, com espaçamento mínimo, e ficam no chão seguindo o relevo. Eles vão até um alvo, seguem um caminho, andam numa
direção ou vagam, andando ou correndo.
- Cada tipo tem o seu anim graph: parado, andando e correndo pela velocidade, com blends entre eles.
- O root motion das animações move os agentes sem voltar para trás quando o ciclo repete, e a reprodução acompanha a
  velocidade para os pés não deslizarem.
- Os agentes desviam uns dos outros, dos repelentes (que também marcam onde não nascer) e das paredes.
- Milhares de agentes tocam em tempo real na viewport, com cache e bake, e aparecem no render (CPU, GPU e Tempo real).
- O template Demonstração traz uma cena pronta.

| Agentes | Passo da simulação |
|---|---|
| 1 000 | 0,77 ms |
| 5 000 | 1,93 ms |
| 10 000 | 3,67 ms |

## Simulação por osso {#bone-sim}
@kind novo
Nova aba **Simulação do osso** nas Propriedades. Cada osso tem a sua própria simulação: mola/jiggle para gordura, barriga
e peito; cadeia para rabo, cabelo, corda e orelhas; pendurado para brincos e bolsas; ou só colisor. Há predefinições,
colisão com o corpo e limites de ângulo.
- Copie a física entre ossos: Copiar/Colar, Copiar para os selecionados e o espelho X.
- A simulação roda por cima da camada **Animated** (as keys): anime primeiro e ligue a simulação depois.
- Influência animável, opção de ver só a animação, bake para keys numa camada própria e desfazer o bake.
- A simulação recomeça no início da linha do tempo e dá o mesmo resultado ao arrastar o tempo.

## Chuva: molhado em tempo real e gotas escorrendo {#rain}
@kind novo
O molhado da chuva aparece a cada quadro no Tempo real e na viewport renderizada. O que entra na chuva molha aos poucos,
o que fica coberto seca (Tempo para secar) e as gotas que batem deixam respingos. Vidros e paredes ganham gotas paradas
e gotas que escorrem para baixo deixando rastro, e o vidro é visto através delas. As gotas vêm da própria chuva ou do
node novo Gotas escorrendo. Há duas predefinições de material novas: Vidro com gotas de chuva e Parede com gotas de
chuva.

## Mover e animar com a chuva ligada {#rain-move}
@kind desempenho
Mover objetos, animar e dar play com a chuva ligada não trava mais. O mapa da chuva é atualizado só onde mudou, numa
thread, e o Tempo real não converte mais a cena a cada movimento.

| Com a chuva ligada | Antes | Agora |
|---|---|---|
| Mover uma caixa | 459 ms | 2,4 ms |
| Mover no Tempo real | 649 ms | 8,5 ms |
| Play no Tempo real, por quadro | 680 ms | 5,6 ms |
| Play com o céu da predefinição de chuva (nuvens com vento), por quadro | 461 ms | 8,5 ms |

## Céus do World consertados {#sky}
@kind correcao
As predefinições de céu agora mostram nuvens de verdade, de poucas nuvens a céu coberto. A tempestade e a chuva ficam
escuras, as nuvens aparecem até perto do horizonte e o ciclo de dia e noite começa de dia. O resultado é o mesmo no Ray
Tracing (CPU e GPU) e no Tempo real. A Prévia do material mostra o céu do mundo e liga o Mundo da cena quando você escolhe
uma predefinição.

| Céu acima de 20° com nuvens | Antes | Agora |
|---|---|---|
| Meio-dia | 0% | 25% |
| Pôr do sol | 5% | 28% |
| Parcialmente nublado | 100% (liso) | 61% |

## Névoa volumétrica leve no Tempo real {#fog}
@kind desempenho
O Volume do mundo vira uma névoa volumétrica em froxels no Tempo real, no estilo da Unreal, com as luzes e as sombras.
Antes ele era ignorado nesse motor. A Prévia do material mostra a névoa de altura. A névoa custa 2,3 ms por quadro a
1080p e 0,3 ms a 640×360.

## DLSS e TSR sem tela preta {#dlss}
@kind correcao
O DLSS (Super Resolution e Ray Reconstruction) no motor Tempo real não deixa mais a imagem preta. A vista diz qual
upscaler está rodando e, se o DLSS não puder rodar, diz o motivo e passa para o TSR.

## Menos rastros ao mover a câmera {#ghosting}
@kind melhoria
Com a câmera andando, a imagem tem menos rastros e menos aspecto "facetado", principalmente perto das luzes. A luz difusa
guarda o histórico quando só a câmera se move e os reflexos não se arrastam mais. A tabela mostra o erro por quadro
contra uma imagem de referência.

| Câmera em movimento | Antes | Agora |
|---|---|---|
| Nativo | 4,5% | 3,4% |
| TSR a 50% | 4,9% | 3,8% |
| Resolução automática mudando | 6,0% | 3,5% |
| DLSS SR | preto | 3,6% |
| Só a luz indireta | 23,8% | 9,4% |

## Travamento da GPU com chuva {#device-lost}
@kind correcao
Girar um objeto com a chuva ligada podia travar a placa de vídeo (VK_ERROR_DEVICE_LOST): a chuva apagava buffers de um
quadro que a GPU ainda ia usar. Isso foi corrigido.

## Sem a janela do console {#console}
@kind melhoria
O Tlender abre sem a janela do console. O log vai para `logs/tlender.log`, ao lado da pasta `crashes`. Para depurar,
`tlender.exe --console` mostra o console.

## Animação de abertura mais calma {#intro}
@kind melhoria
A animação de abertura ficou mais calma, com cerca de 5,9 segundos. Cada etapa (simulação, modelagem, texturização e
animação) tem o seu tempo e o nome embaixo do símbolo. O pincel pinta o T traço a traço, com nuvens de tinta, e a cor só
aparece onde ele passa. O programa continua carregando por trás, e um clique ou uma tecla pula a animação.

## Aviso de versão nova em destaque {#update}
@kind melhoria
Quando há uma versão nova, a tela de abertura mostra um cartão na cor de destaque com a versão, um resumo das novidades e
os botões Atualizar e Depois. Um selo fica na barra de status até você atualizar ou pular aquela versão.
