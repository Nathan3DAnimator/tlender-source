# Tlender Mobile 0.08
@date 2026-11-13
@summary .blend um para um (drivers, hair, câmeras e cortes), Texture Graph ao vivo nos materiais, em 16 bits, Bake de texturas e "#frame" em qualquer campo.

Estas são as notas da versão 0.08 do Tlender Mobile: as novidades do PC da 0.24, com o mesmo código.

## O .blend do Blender um para um {#blend}
@kind melhoria
Abrir e salvar o .blend fica igual ao Blender: todos os drivers de um rig (os dos dados da Armature, rotação Euler de
osso, ocultar osso, propriedades das restrições, variáveis de contexto), o hair por partículas fio a fio e o hair novo
(Curves), os cortes de câmera de qualquer cena e os strips de Cena do Sequencer, as câmeras completas (panorâmicas,
profundidade de campo, Movie Clips e Camera Solver), propriedades customizadas de todo tipo, todos os mapas UV, atributos
e normais customizadas. O hair também passa a ser exportado para o .blend.

## Texture Graph ao vivo nos materiais, em 16 bits {#texgraph}
@kind novo
Cada Saída de um Grafo de texturas aparece no seletor de imagem do node Image Texture: o material usa a textura direto,
sem exportar, e muda com o grafo, que pode ser animado com keyframes e drivers. As texturas do grafo e os PNG de 16 bits
chegam ao render com os 16 bits, e o grafo é feito sem travar a tela.

## Bake de texturas {#texgraph-bake}
@kind novo
O botão Bake... do Grafo de texturas grava as Saídas em arquivos PNG de 16 bits: estática ou animada em loop.

## "#frame" em qualquer campo {#field-expressions}
@kind melhoria
Digitar "#frame" ou outra expressão em qualquer campo animável cria um driver nele, como no Blender.
