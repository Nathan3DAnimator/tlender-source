# Tlender Mobile 0.20
@date 2026-11-21
@summary La cara del mocap en personajes con solo mandíbula, ojos y párpados; el Retarget respeta los Limit Rotation y Limit Location del rig.

Estas son las notas de la versión 0.20 de Tlender Mobile: la cara del mocap en cualquier personaje y los límites del rig.

## Cara en personajes con partes {#rosto-partes}
@kind novo
Un personaje con solo parte de la cara (mandíbula, ojos y párpados en huesos, sin labios ni shape keys) recibe la cara del
mocap en lo que tiene: la boca se abre con la mandíbula, los ojos miran a los lados y arriba y abajo como en el vídeo, y
los párpados parpadean y se entrecierran. El ángulo de cierre de los párpados se mide en el propio rig. Shape keys de
expresión junto con ojos en huesos (como en los personajes de la serie) también funcionan. Lo que el personaje no tiene
va a la parte más cercana (cerrar la boca con la mandíbula, el centro de la ceja con sus lados).

## Límites del rig en el Retarget {#limites-rig}
@kind novo
Cuando un hueso del personaje tiene **Limit Rotation** o **Limit Location** (en espacio local), el Retarget, el horneado y
la cara graban las keys dentro de esos límites, como lo haría el rig: ninguna key pasa del límite y los huesos de abajo
compensan lo que el de arriba no pudo hacer. Un slider del panel de cara se detiene en su fin, y un ojo donde su control
lo permite.
