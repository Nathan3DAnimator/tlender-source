# Tlender Mobile 0.12
@date 2026-11-14
@summary Sem esperar os kernels da GPU: imagem na hora no F12 e na vista Renderizada, compilação em segundo plano, cache por kernel e barra de progresso de verdade. Os portais foram retirados.

Estas são as notas da versão 0.12 do Tlender Mobile: as novidades do PC da 0.28, com o mesmo código.

## Imagem na hora {#kernels-preview}
@kind desempenho
O F12 e a vista Renderizada mostram a imagem quase na hora (na cena de teste, de 34,8 s para 0,6 s) com uma prévia de
materiais simplificados enquanto o kernel completo termina, e trocam sozinhos para ele, sem tela preta. A imagem final é
a mesma de quem esperou.

## Kernels em segundo plano e guardados {#kernels-cache}
@kind desempenho
Os kernels compilam em segundo plano sem travar nada, começando pelo que a cena aberta usa. Ficam guardados um por um: a
segunda abertura deixa tudo pronto em 0,3 s, e depois de uma atualização só o que mudou recompila. O cache ocupa menos
espaço (118 MB no lugar de 296 MB) e se limpa sozinho. Na primeira abertura desta versão o cache antigo é apagado e tudo
compila uma vez, em segundo plano.

## Tempo real compila mais rápido {#kernels-realtime}
@kind desempenho
O Tempo real compila só os grupos de nodes que a cena usa: do F12 à imagem, de 128 s para 56 s numa cena com muitos
nodes.

## Barra de progresso de verdade {#kernels-bar}
@kind correcao
A barra "Compilando os kernels da GPU" ficava parada. Agora anda com o tempo real e diz o que está compilando e quanto
falta (por exemplo, "kernel da cena: 86%, falta ~2 s").

## Portais retirados {#portals-removed}
@kind melhoria
Os portais entre cenas da 0.27 foram retirados. Arquivos salvos com portais continuam abrindo: o portal some, com um
aviso. As várias cenas, as View Layers e a cena dentro de cena continuam.
