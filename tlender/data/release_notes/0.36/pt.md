# Tlender 0.36
@date 2026-11-20
@summary Correção: a 0.35 fechava ao abrir quando a interface salva tinha um editor Retarget; e a abertura segura, que abre com as abas de fábrica depois de uma abertura que fechou.

Estas são as notas da versão 0.36: uma correção da 0.35.

## A 0.35 fechava ao abrir {#retarget-crash}
@kind correcao
Com um editor Retarget na interface salva e sem armature num dos lados, o Tlender fechava logo ao abrir (o botão Limpar
mapa). Corrigido. **Se a 0.35 fecha ao abrir no seu PC**, ela não consegue se atualizar sozinha: baixe
`Tlender-0.36-win64.zip` nesta página e extraia por cima da pasta do Tlender.

## Abertura segura {#abertura-segura}
@kind melhoria
Se uma abertura fechar nos primeiros segundos, a próxima abre com as abas de fábrica (a sua interface continua salva nas
preferências) e procura atualização na hora, para a correção chegar.
