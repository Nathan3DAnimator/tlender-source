# Tlender 0.24
@date 2026-11-13
@summary .blend um para um (drivers, hair, câmeras e cortes), Texture Graph ao vivo nos materiais, em 16 bits e na GPU, Bake de texturas e "#frame" em qualquer campo.

Estas são as notas da versão 0.24: abrir e salvar o .blend do Blender igual a ele, e o Grafo de texturas direto nos
materiais.

## Drivers do .blend iguais ao Blender {#blend-drivers}
@kind melhoria
Os drivers de um rig do Blender agora vêm todos: os dos dados da Armature (o "rubber tweak" do Rigify), rotação Euler de
osso, ocultar osso, desligar restrição e qualquer propriedade de restrição, variáveis de contexto, Use Self, até 16
variáveis, as funções de math das expressões e os modificadores da curva do driver. Numa cena real com 370 drivers, os 370
entram e avaliam como no Blender (antes entravam 146). A exportação grava os mesmos drivers e o Blender os lê válidos.

## Hair do .blend fio a fio {#blend-hair}
@kind melhoria
O hair por partículas do Blender sai igual, fio a fio: filhos Interpolados e Simples, clump, roughness (inclusive a
aleatória e a das pontas), kink, twist, comprimento, grupos de vértices e o raio do Cycles. O hair novo (Curves) com
Interpolate e Generate Hair Curves também. E o Tlender passa a exportar hair para o .blend, abrindo igual no Blender
4.0 a 5.3.

## Câmeras e cortes de câmera do .blend {#blend-cameras}
@kind melhoria
Os cortes de câmera (marcadores ligados a câmeras) vêm de qualquer cena, inclusive com câmeras em coleções excluídas ou
linkadas, e os strips de Cena do Sequencer com câmera própria viram shots. As câmeras vêm completas: as 7 panorâmicas,
deslocamento, sensor, profundidade de campo com objeto ou osso de foco, Movie Clips e o Camera Solver do rastreamento, e o
céu do Mundo. Tudo vai e volta pelo .blend.

## O resto do .blend um para um {#blend-rest}
@kind melhoria
Propriedades customizadas de todo tipo vêm e voltam (textos, listas, grupos, ligações a outros dados), em objetos,
ossos, malhas, materiais e armatures. As malhas trazem todos os mapas UV, os atributos (cores e outros) e as normais
customizadas; o modificador Edge Split, o espaço Custom das restrições, o Array ajustado à curva e os blocos de texto
também. O relatório da importação diz item por item o que ficou de fora e por quê.

## Texture Graph ao vivo nos materiais {#texgraph-live}
@kind novo
Cada Saída de um Grafo de texturas aparece no seletor de imagem do node Image Texture (seção "Grafos de texturas"): o
material usa a textura direto, sem exportar, e muda junto com o grafo. Os valores dos nodes do grafo recebem keyframes e
drivers, então dá para fazer texturas animadas.

## 16 bits e grafos pesados sem travar {#texgraph-16bit}
@kind novo
As texturas do grafo e os PNG de 16 bits chegam com os 16 bits no render (antes viravam 8). O grafo roda na GPU: um grafo
de 4096 animado toca a 60 quadros por segundo; sem GPU ele é feito em segundo plano e a viewport nunca espera. O tamanho
na viewport pode ser menor que o do render (Automático, até 2048).

## Bake de texturas {#texgraph-bake}
@kind novo
O botão Bake... do Grafo de texturas grava as Saídas em arquivos (PNG de 16 bits por padrão): estática, do quadro atual,
ou animada, uma sequência de imagens em loop. Os materiais que usavam o grafo passam a usar os arquivos.

## Contas e "#frame" em qualquer campo {#field-expressions}
@kind melhoria
Digitar "#frame", "#sin(frame/10)" ou outra expressão em qualquer campo animável cria um driver nele, como no Blender (antes
só nos campos de transformação). As contas ("30+20", "1m + 30cm") continuam valendo em todo campo.
