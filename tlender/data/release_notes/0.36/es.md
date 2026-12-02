# Tlender 0.36
@date 2026-11-20
@summary Corrección: la 0.35 se cerraba al abrir cuando la interfaz guardada tenía un editor Retarget; y la apertura segura, que abre con las pestañas de fábrica después de una apertura que se cerró.

Estas son las notas de la versión 0.36: una corrección de la 0.35.

## La 0.35 se cerraba al abrir {#retarget-crash}
@kind correcao
Con un editor Retarget en la interfaz guardada y sin armature en uno de sus lados, Tlender se cerraba al abrir (el botón
Limpiar mapa). Corregido. **Si la 0.35 se cierra al abrir en su PC**, no puede actualizarse sola: descargue
`Tlender-0.36-win64.zip` en esta página y extráigalo encima de la carpeta de Tlender.

## Apertura segura {#abertura-segura}
@kind melhoria
Si una apertura se cierra en sus primeros segundos, la siguiente abre con las pestañas de fábrica (su interfaz sigue
guardada en las preferencias) y busca una actualización enseguida, para que llegue la corrección.
