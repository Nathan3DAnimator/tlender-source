# Tlender Mobile 0.23
@date 2026-11-22
@summary Muito mais rápido com personagens cheios de modificadores e com cenas de milhares de objetos: um personagem com seis modificadores sobre o esqueleto toca a animação 15 vezes mais rápido, uma cena de 10 mil objetos 10 vezes; o Outliner e a viewport não pesam mais com muitos objetos.

Estas são as notas da versão 0.23 do Tlender Mobile: desempenho na animação, nos modificadores e na viewport (os números foram medidos no PC).

## Modificadores sobre o esqueleto {#mods-esqueleto}
@kind desempenho
Num personagem com Mirror, Armature, Delta Mush, Subdivisão, Solidify e Displace (240 mil vértices no fim) o quadro da animação
caiu de 134 ms para 9 ms em média: o play passou de 7 para mais de 100 quadros por segundo na viewport. Displace, Delta Mush,
Lattice, Shrinkwrap, Surface Deform e os outros deformadores agora só movem os vértices do quadro anterior, sem copiar a malha
inteira; o Solidify depois deles também; as etapas do meio da pilha não recalculam o sombreamento que ninguém vê; e a roupa
subdividida não fica mais presa num núcleo só do processador. O resultado é o mesmo de antes.

## Cenas com muitos objetos separados {#muitos-objetos}
@kind desempenho
Com 10 mil objetos a cena tocava a 4 quadros por segundo e agora toca a 37; parada, a avaliação caiu de 69 ms para 5 ms.
Várias partes do programa procuravam, para cada objeto, em todos os modificadores ou vínculos da cena (física, deformações,
envio das malhas para a placa de vídeo): agora cada objeto acha os seus direto.

## A viewport desenha só o que aparece {#recorte-vista}
@kind desempenho
Os objetos fora do enquadramento da vista não são mais desenhados (antes tudo era desenhado e descartado pela placa de vídeo).
Personagens deformados pela placa de vídeo e as sombras continuam completos.

## Outliner com milhares de objetos {#outliner}
@kind desempenho
O Outliner levava 60 ms por quadro numa cena de 10 mil objetos e agora leva menos de 1 ms: as linhas fora da área visível
só reservam o espaço delas, e a lista da Scene Collection é montada de uma vez.

## Spline Wrap com o sombreamento certo {#spline-wrap}
@kind correcao
Depois de entortar a malha pela curva, o Spline Wrap mantinha o sombreamento da malha reta; agora ele acompanha a forma nova.
