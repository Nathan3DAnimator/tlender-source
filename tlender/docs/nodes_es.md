# Referencia de nodos de Tlender (español). Formato en src/docs_nodes.h.
# Cada nodo: @node <idname>, un párrafo de lo que hace, in/out/prop de los sockets que piden explicación, consejos (-),
# notas (>) y un @example (Nodo:salida > Nodo:entrada; ...). Los sockets sin línea propia usan las de "@node *".
# Las claves (nombres de sockets, etiquetas de propiedades) son las mismas en los tres idiomas: las propiedades van por
# su etiqueta en portugués.

@node *
in Vector: Las coordenadas donde se lee el nodo. Sin conexión: las coordenadas Generado del objeto (texturas procedurales) o el mapa UV (imágenes).
in Normal: La normal usada en el sombreado. Sin conexión, la normal de la superficie; conecta un Mapa normal o un Relieve para detalles.
in Tangent: La dirección de la anisotropía en la superficie. Sin conexión, la tangente de la superficie (por la UV).
in Color: El color.
in Roughness: La rugosidad: 0 es liso como un espejo, 1 es mate.
in IOR: El índice de refracción (vidrio 1,5; agua 1,333; diamante 2,42).
in Fac: El factor: 0 no cambia nada, 1 aplica el efecto entero.
in Factor: El factor: 0 no cambia nada, 1 aplica el efecto entero.
in Strength: La intensidad.
in Scale: La escala del patrón: valores mayores hacen el patrón más pequeño y más repetido.
in Density: La densidad del medio: valores mayores hacen el volumen más opaco.
in Anisotropy: La dirección de la dispersión: negativo dispersa hacia atrás, 0 por igual, positivo hacia delante.
in Distortion: Deforma las coordenadas con ruido antes de leer el patrón.
in Detail: Cuántas capas (octavas) de detalle fino se suman.
in Randomness: Cuánto se alejan las celdas de una cuadrícula regular (0 = cuadrícula, 1 = aleatorio).
in Bump: Fuerza del relieve que crea el propio material.
in Wetness: Humedad: oscurece el color, deja la superficie lisa y con brillo de agua.
in Time: El tiempo de la animación: conecta una key o un driver para animar.
in Shader: Un shader (BSDF, emisión o volumen).
in Shader_001: El segundo shader.
in Image: La imagen de entrada.
in Alpha: El alfa (opacidad): 0 transparente, 1 opaco.
in Mask: La máscara: dónde vale el efecto (1) o no (0).
in Value: El valor de entrada.
in X: El componente X.
in Y: El componente Y.
in Z: El componente Z.
in Emission Strength: La intensidad de la luz emitida.
in Emission Color: El color de la luz emitida.
in Absorption Color: El color que absorbe el medio (la luz que lo atraviesa pierde ese color).
in Temperature: La temperatura en Kelvin.
in Pose: La pose que llega (de un clip, mezcla u otro nodo de pose).
in Alfa: Cuánto vale el nodo: 0 deja la pose que llega como está, 1 aplica el efecto entero.
in Interpolation: Cómo se leen los píxeles después de transformar: Más cercano (bloques), Bilineal (suave), Bicúbica (más nítida) o Anisotrópica.
in Extension X: Qué aparece fuera de la imagen en horizontal: Recortar (transparente), Extender (repite el borde) o Repetir (en mosaico).
in Extension Y: Qué aparece fuera de la imagen en vertical: Recortar, Extender o Repetir.
in Sun Position: La posición del sol en la imagen (0 a 1 en X e Y).
in Size: El tamaño del efecto.
in Type: El tipo de operación (las opciones están abajo).
out BSDF: El shader de superficie: conéctalo a la Superficie de la Salida de material o a un Mezclar/Sumar shader.
out Volume: El shader de volumen: conéctalo a la entrada Volumen de la Salida de material.
out Color: El color resultante.
out Fac: El valor resultante (en general de 0 a 1), bueno para máscaras y para la Rampa de color.
out Vector: El vector resultante.
out Value: El valor resultante.
out Result: El resultado.
out Image: La imagen resultante.
out Alpha: El alfa (opacidad) resultante.
out Normal: La normal resultante: conéctala a la entrada Normal de un shader.
out Height: La altura del patrón: conéctala a un Relieve o al Desplazamiento.
out Random: Un número aleatorio de 0 a 1 por celda (o por elemento), para variar el color o el tamaño.
out Distance: La distancia al punto o al borde más cercano.
out Mask: La máscara resultante (0 a 1).
out Pose: La pose calculada, para otro nodo de pose o para la Pose de salida.
prop Distribuição: El modelo de microfacetas: Multiscatter GGX conserva la energía en superficies ásperas (no oscurece), GGX es el clásico.
prop Interpolação: Cómo se calculan los puntos entre muestras.
prop Extensão: Qué ocurre fuera del intervalo.
prop Emissão: Qué hace la emisión del material: Ilumina la escena (como en Blender, la superficie es una luz), Solo se ve (la ven la cámara y los reflejos, sin iluminar nada) o Solo se ve, con sombra (y las sombras de las luces la oscurecen: el metraje del Recorte en la cámara).
prop Espaço de cor: sRGB para colores (fotos, texturas de color); Non-Color para datos (normales, rugosidad, máscaras).
prop Tipo: El tipo del nodo (las opciones están al lado).
prop Modo: El espacio de color o el modo de operación.
prop Operação: La operación calculada (las opciones están al lado).
prop Limitar: Limita el resultado entre 0 y 1.
prop Espaço: En qué espacio están los vectores.
prop Eixo: El eje a lo largo del cual se estira el patrón.
prop Inverter: Invierte el sentido del efecto.

# ---------------------------------------------------------------- Shader: Entrada

@node ShaderNodeTexCoord
@tags coordenadas uv generado objeto camara ventana reflexion mapeo
Da las coordenadas del punto sombreado en varios espacios, para conectar al Vector de las texturas (casi siempre pasando por un Mapeo).
out Generated: Coordenadas de 0 a 1 dentro de la caja del objeto (sin deformar): el valor por defecto de las texturas procedurales.
out Normal: La normal en el espacio del objeto.
out UV: El mapa UV de la malla (el valor por defecto de las imágenes).
out Object: La posición en el espacio del objeto (en metros): la textura sigue al objeto y no se estira con la caja.
out Camera: La posición en el espacio de la cámara.
out Window: La posición en la pantalla (0 a 1), para efectos fijos en la imagen.
out Reflection: La dirección reflejada, para mapas de entorno falsos.
@example ShaderNodeTexCoord:Object > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeNewGeometry
@tags geometria posicion normal tangente incidente cara trasera backfacing
Da datos geométricos del punto sombreado en espacio del mundo.
out Position: La posición del punto en el mundo.
out Normal: La normal de sombreado (suave o facetada).
out Tangent: La tangente de la superficie.
out True Normal: La normal geométrica del triángulo, sin el suavizado.
out Incoming: La dirección de donde viene el rayo (hacia la cámara, en los rayos de cámara).
out Backfacing: 1 cuando el rayo da en la cara trasera, 0 en la delantera: bueno para materiales de dos caras.
out Pointiness: cuánto sobresale la superficie: 0,5 en lo plano, más en las aristas que salen, menos en los rincones (como en Cycles; se calcula por vértice, así que la malla necesita vértices donde se ve el desgaste). Con un Color Ramp hace el desgaste de las aristas.
@example ShaderNodeNewGeometry:Backfacing > ShaderNodeMixShader:Fac; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader_001

@node ShaderNodeObjectInfo
@tags objeto informacion aleatorio indice ubicacion color
Da datos del objeto al que pertenece el material: varía el color de copias con el mismo material con Aleatorio.
out Location: La posición del origen del objeto en el mundo.
out Color: El color del objeto (Propiedades > Objeto > Visualización en el viewport); en una partícula, su color.
out Object Index: El índice del objeto (pass index).
out Random: Un número de 0 a 1 distinto para cada objeto, fijo entre fotogramas.
@example ShaderNodeObjectInfo:Random > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeLightPath
@tags camino de luz rayo camara sombra difuso profundidad trucos
Dice qué tipo de rayo sombrea el punto (1 sí, 0 no), para trucos como una luz que no se ve en la cámara o un vidrio que deja pasar la sombra.
out Is Camera Ray: 1 para los rayos que salen de la cámara (lo que se ve directamente).
out Is Shadow Ray: 1 para los rayos de sombra (comprobando si llega la luz).
out Is Diffuse Ray: 1 tras un rebote difuso.
out Is Glossy Ray: 1 tras un rebote brillante (reflejos).
out Is Singular Ray: 1 tras un rebote perfectamente liso (espejo, vidrio liso).
out Is Reflection Ray: 1 tras una reflexión.
out Is Transmission Ray: 1 tras atravesar una superficie (vidrio).
out Ray Length: La longitud del rayo hasta este punto (espesor dentro del vidrio, por ejemplo).
out Ray Depth: Cuántos rebotes lleva el camino.
out Diffuse Depth: Cuántos rebotes difusos.
out Glossy Depth: Cuántos rebotes brillantes.
out Transparent Depth: Cuántas superficies transparentes atravesó.
out Transmission Depth: Cuántas transmisiones (vidrio) atravesó.
@example ShaderNodeLightPath:Is Camera Ray > ShaderNodeMixShader:Fac; ShaderNodeBsdfTransparent:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeFresnel
@tags fresnel borde angulo reflexion
Da la fracción de luz que refleja un dieléctrico según el ángulo de visión (0 de frente, hasta 1 en los bordes): mezcla vidrios o brillos a mano.
in IOR: El índice de refracción que da la curva.
out Fac: La reflectancia de Fresnel en el ángulo de visión.
@example ShaderNodeFresnel:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeLayerWeight
@tags peso de capa fresnel frontal facing borde
Da factores que dependen del ángulo de visión, para materiales en capas (barniz, efecto de borde).
in Blend: Desplaza la curva: valores mayores hacen el borde más ancho.
out Fresnel: Un Fresnel con la mezcla en lugar del IOR.
out Facing: 0 mirando de frente, 1 de lado (rasante): bueno para brillo de borde (rim).
@example ShaderNodeLayerWeight:Facing > ShaderNodeMixShader:Fac; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGB
@tags color constante rgb
Un color constante, elegido en el propio nodo, para conectar a varias entradas a la vez.
out Color: El color elegido.
@example ShaderNodeRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeValue
@tags valor numero constante
Un número constante, editado en el nodo, para conectar a varias entradas (un control común para varias texturas).
out Value: El número elegido.
@example ShaderNodeValue:Value > ShaderNodeTexNoise:Scale; ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeUVMap
@tags mapa uv coordenadas
Da las coordenadas del mapa UV de la malla (Tlender tiene un mapa UV por malla).
out UV: Las coordenadas UV.
@example ShaderNodeUVMap:UV > ShaderNodeTexChecker:Vector; ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAttribute
@tags atributo humedad espuma velocidad edad grupo de vertices simulacion
Lee un atributo de la malla por el nombre (los que graban las simulaciones: wetness, foam, velocity, age, depth...), un grupo de vértices o el mapa UV. Un atributo que no existe da cero.
prop Fonte: Por el nombre (el campo bajo el nodo) o el Mapa UV.
out Color: El atributo como color.
out Vector: El atributo como vector.
out Fac: El atributo como número (la media de un color).
out Alpha: El alfa del atributo (1 cuando no tiene).
- En un objeto Volumen, el mismo nodo lee una rejilla por el nombre (density, temperature, flame...).
@example ShaderNodeAttribute:Fac > TlShaderNodeWetness:Wetness; TlShaderNodeWetness:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetness:Roughness > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVertexColor
@tags atributo de color color de vertice vertex color
Lee un atributo de color de la malla por el nombre (vacío: el primer atributo de color).
out Color: El color del atributo.
out Alpha: El alfa del atributo.
@example ShaderNodeVertexColor:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAmbientOcclusion
@tags oclusion ambiental ao suciedad esquinas
En Blender calcula la oclusión ambiental con rayos. En Tlender es una aproximación: AO es siempre 1 y el color pasa tal cual.
prop Interior: Mide la oclusión hacia dentro de la superficie (Blender lo usa para objetos finos).
prop Só local: Solo el propio objeto ocluye.
in Color: El color que sale multiplicado por la oclusión.
in Distance: Hasta dónde buscan obstáculos los rayos.
out Color: El color de entrada por la oclusión.
out AO: La oclusión: 1 abierto, 0 cerrado.
@example ShaderNodeAmbientOcclusion:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBevel
@tags bisel bevel aristas redondeadas
En Blender redondea las aristas vivas en el sombreado. En Tlender la normal pasa tal cual (usa el modificador Bisel en la geometría).
in Radius: El radio del redondeo.
out Normal: La normal redondeada.
@example ShaderNodeBevel:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeWireframe
@tags alambre wireframe aristas
En Blender da 1 cerca de las aristas de los triángulos. En Tlender da siempre 0.
prop Tamanho em pixels: El ancho en píxeles de pantalla, no en unidades del mundo.
in Size: El ancho de la línea.
out Fac: 1 sobre las aristas, 0 en el resto.
@example ShaderNodeWireframe:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeHairInfo
@tags hair pelo cabello hebra raiz punta
Da datos de la hebra de hair sombreada: varía el color de la raíz a la punta y entre hebras.
out Is Strand: 1 en las hebras de hair, 0 en las superficies.
out Intercept: La posición a lo largo de la hebra: 0 en la raíz, 1 en la punta.
out Length: La longitud de la hebra.
out Thickness: El grosor de la hebra en el punto.
out Tangent Normal: La normal de la hebra girada hacia la cámara.
out Random: Un número de 0 a 1 por hebra.
out Root UV: La UV de la superficie donde nace la hebra (leer la textura de la piel en la raíz).
out Surface Color: El color del material de la superficie en la raíz (modo Color de la superficie del hair).
@example ShaderNodeHairInfo:Intercept > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfHairPrincipled:Color; ShaderNodeBsdfHairPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeParticleInfo
@tags particula edad vida velocidad indice color
Da datos de la partícula que se dibuja (esferas y objetos instanciados): el color por la edad, por ejemplo.
out Index: El número de la partícula.
out Random: Un número de 0 a 1 por partícula.
out Age: La edad en fotogramas.
out Lifetime: La vida en fotogramas (Edad / Vida va de 0 a 1).
out Location: La posición de la partícula.
out Size: El tamaño de la partícula.
out Velocity: La velocidad.
out Angular Velocity: La velocidad de rotación.
out Color: El color del módulo Color a lo largo de la vida (si no, el del objeto).
@example ShaderNodeParticleInfo:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumeInfo
@tags volumen humo fuego densidad temperatura llama rejilla
Lee las rejillas de un objeto Volumen (simulación de humo o archivo VDB).
out Color: La rejilla de color del humo.
out Density: La densidad.
out Flame: La llama (0 a 1).
out Temperature: La temperatura.
@example ShaderNodeVolumeInfo:Density > ShaderNodeVolumePrincipled:Density; ShaderNodeVolumePrincipled:Volume > ShaderNodeOutputMaterial:Volume

# ---------------------------------------------------------------- Shader: Shader

@node ShaderNodeBsdfPrincipled
@tags principled pbr material metal plastico vidrio piel subsuperficie capa barniz emision
El shader de uso general, el mismo de Blender 4.x/5.x: un material físico en capas (base difusa o metálica, especular, transmisión, subsuperficie, capa, terciopelo y emisión) que cubre casi todo material real con pocos controles.
in Base Color: El color de la superficie (difuso en los dieléctricos, el color del reflejo en los metales).
in Metallic: 0 = dieléctrico (plástico, madera, piel), 1 = metal. Valores intermedios solo en las transiciones (óxido, suciedad).
in Roughness: La rugosidad del reflejo: 0 espejo, 0,5 plástico satinado, 1 mate.
in IOR: El índice de refracción del dieléctrico (el reflejo de frente y la refracción de la transmisión).
in Alpha: La opacidad: 0 hace la superficie invisible (recortes de hojas, pelo en tarjetas).
in Diffuse Roughness: La rugosidad del difuso (Oren-Nayar): hace materiales como arcilla y tela más planos de frente.
in Subsurface Weight: Cuánta luz entra y se dispersa por dentro (piel, cera, mármol, leche).
in Subsurface Radius: Hasta dónde viaja la luz por dentro en cada canal (rojo más lejos en la piel).
in Subsurface Scale: Multiplica el radio: el tamaño de la dispersión en metros.
in Subsurface IOR: El índice de refracción de la capa de subsuperficie.
in Subsurface Anisotropy: La dirección de la dispersión dentro del material.
in Specular IOR Level: Ajusta la fuerza del reflejo de los dieléctricos (0,5 = el IOR físico; 0 quita el reflejo).
in Specular Tint: Tiñe el reflejo de los dieléctricos (efectos artísticos; en la física es blanco).
in Anisotropic: Estira el reflejo en una dirección (metal cepillado, pelo).
in Anisotropic Rotation: Gira la dirección de la anisotropía (0 a 1 = una vuelta).
in Transmission Weight: Cuánta luz atraviesa como vidrio: 1 con Rugosidad 0 es vidrio transparente.
in Coat Weight: Una capa de barniz encima (pintura de coche, madera barnizada).
in Coat Roughness: La rugosidad del barniz.
in Coat IOR: El índice de refracción del barniz.
in Coat Tint: El color del barniz (tiñe lo de abajo).
in Coat Normal: La normal del barniz (un relieve solo en la capa de arriba).
in Sheen Weight: Un brillo aterciopelado en los bordes (tela, melocotón).
in Sheen Roughness: El ancho del aterciopelado.
in Sheen Tint: El color del aterciopelado.
in Emission Color: El color de la luz que emite la superficie.
in Emission Strength: La intensidad de la emisión (0 apaga; 1 = el color emitido tal cual). La superficie se vuelve luz e ilumina la escena.
in Thin Film Thickness: El grosor de una película fina en nanómetros (pompa de jabón, aceite): colores iridiscentes.
in Thin Film IOR: El índice de refracción de la película.
in Transmission Dispersion Scale: Cuánto separa los colores la transmisión (0 = nada, 1 = el número de Abbe tal cual): arcoíris de prisma y el fuego del diamante.
in Transmission Dispersion Abbe Number: El número de Abbe del material: menor = más dispersión (diamante 55, vidrio común 50 a 60, vidrio flint 30, plásticos 30 a 50).
- Para metal: Metálico 1 y el color en Color base. Para vidrio: Transmisión 1 y Rugosidad 0.
- Las texturas de datos (rugosidad, metálico) usan el espacio de color Non-Color.
prop Método da subsuperfície: Cómo viaja la luz por dentro: Random Walk (el predeterminado: sigue la luz dentro de la malla), Random Walk (Skin) (para piel, usa el IOR de la subsuperficie) o Christensen-Burley (dispersión más corta y suave).
prop Método da subsuperfície: Random Walk (el predeterminado, preciso), Random Walk (Skin) (para piel: usa el IOR de la subsuperficie) o Christensen-Burley (más rápido, más suave).
@example ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfDiffuse
@tags difuso lambert oren nayar mate
Reflexión difusa pura (Lambert; Oren-Nayar con rugosidad): superficies totalmente mates como tiza o papel.
in Roughness: 0 es Lambert; por encima, Oren-Nayar (más plano de frente, como la arcilla).
@example ShaderNodeBsdfDiffuse:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfAnisotropic
@tags brillante glossy espejo metal reflejo anisotropico
Reflexión especular (GGX): espejos y metales usado solo; mezclado, la capa de brillo de otros materiales.
in Anisotropy: Estira el reflejo a lo largo de la tangente (metal cepillado).
in Rotation: Gira la dirección de la anisotropía.
@example ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfGlass
@tags vidrio refraccion transparente agua
Vidrio: refleja y refracta según el Fresnel, con el color tiñendo lo que lo atraviesa.
in Color: El color del vidrio (multiplica la luz reflejada y refractada).
in Anisotropy: Estira el brillo y el desenfoque de la refracción a lo largo de la tangente (vidrio cepillado, plástico rayado).
in Rotation: Gira la dirección de la anisotropía.
in Thin Film Thickness: El grosor de una película fina sobre el vidrio, en nanómetros: colores iridiscentes en el reflejo.
in Thin Film IOR: El índice de refracción de la película.
@example ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfRefraction
@tags refraccion vidrio lente agua transmision
Solo la parte refractada del vidrio, sin reflejo ni Fresnel: la luz pasa entera, teñida por el color. Mézclalo con un Brillante mediante un Fresnel para armar tu propio vidrio.
in Color: El color que tiñe la luz que atraviesa.
@example ShaderNodeBsdfRefraction:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfToon
@tags toon dibujo anime cel npr estilizado
Sombreado de dibujo animado: la luz dentro de un cono queda plana y corta seco en el borde (o suave, con Suave). Difuso para las bandas de sombra, Brillante para un brillo en forma de mancha.
in Color: El color de la banda iluminada.
in Size: El tamaño del cono de luz (1 = 90 grados): mayor = más área iluminada (Difuso) o un brillo más grande (Brillante).
in Smooth: El ancho de la transición entre luz y sombra (0 = corte seco).
prop Componente: Difuso (la luz alrededor de la normal) o Brillante (alrededor del reflejo).
- Para un look de anime, suma un Toon Difuso de Tamaño 0,5 a un Toon Brillante de Tamaño 0,05 y usa luces simples.
@example ShaderNodeBsdfToon:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfMetallic
@tags metal metalico oro cobre plata aluminio conductor
Un metal de verdad: refleja con el Fresnel de un conductor. Tinte F82 usa el color de frente y el del borde; Conductor físico usa el IOR y la extinción medidos del metal (tablas de n y k).
in Base Color: El color del metal visto de frente (Tinte F82).
in Edge Tint: El color del metal visto de lado, cerca del borde (Tinte F82).
in IOR: La parte real del índice de refracción complejo, por canal R, G, B (Conductor físico).
in Extinction: La parte imaginaria (k) del índice, por canal (Conductor físico): cuánto absorbe el metal.
in Anisotropy: Estira el brillo a lo largo de la tangente (metal cepillado).
in Rotation: Gira la dirección de la anisotropía.
in Thin Film Thickness: El grosor de una película sobre el metal, en nanómetros (todavía no cambia el metal: ver la nota del motor).
in Thin Film IOR: El índice de refracción de la película.
prop Fresnel: Tinte F82 (colores) o Conductor físico (IOR y extinción).
@example ShaderNodeBsdfMetallic:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLayer
@tags capa layer barniz recubrimiento apilar materialx
Pone un shader sobre otro como una capa de verdad: el de abajo solo recibe la luz que el de arriba deja pasar, sin energía de más. Un Brillante o un Aterciopelado encima se vuelve barniz o terciopelo sobre cualquier material; un shader opaco encima cubre el de abajo donde lo diga la Cobertura.
in Coverage: Dónde existe la capa de arriba (0 = solo el de abajo, 1 = la capa entera). Conecta una máscara para rayones, polvo o pintura descascarada.
in Top: El shader de arriba (barniz, aterciopelado, película u otro material).
in Bottom: El shader de abajo, oscurecido por lo que refleja el de arriba.
out Shader: El material apilado (conéctalo a la Salida del material o a otra capa).
- A diferencia de Mezclar shader, que reparte la superficie entre dos materiales, la capa los apila: barniz sobre madera, cera sobre piel, polvo sobre metal.
@example ShaderNodeBsdfAnisotropic:BSDF > TlShaderNodeLayer:Top; ShaderNodeBsdfDiffuse:BSDF > TlShaderNodeLayer:Bottom; TlShaderNodeLayer:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfTranslucent
@tags translucido hoja papel pantalla de lampara
Luz difusa que atraviesa la superficie (hojas, papel, pantallas): el lado trasero iluminado se ve por delante.
@example ShaderNodeBsdfTranslucent:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfTransparent
@tags transparente invisible recorte alfa
Deja pasar la luz sin desviarla, teñida por el color: blanco es invisible. Mézclalo con otro shader por una máscara para recortes.
in Color: El color que filtra la luz (blanco = totalmente transparente).
@example ShaderNodeTexChecker:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfTransparent:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfSheen
@tags terciopelo sheen tela
El brillo aterciopelado de las microfibras (terciopelo, polvo): luz dispersada en los bordes. Súmalo a una base difusa.
in Roughness: El ancho del brillo en los bordes.
@example ShaderNodeBsdfSheen:BSDF > ShaderNodeAddShader:Shader_001; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeAddShader:Shader; ShaderNodeAddShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeEmission
@tags emision luz brillo neon lampara
Hace que la superficie emita luz: la malla se vuelve una luz que ilumina la escena (con muestreo de luz, como en Cycles).
in Strength: La intensidad: 1 muestra el color tal cual; por encima brilla e ilumina más.
out Emission: El shader de emisión.
@example ShaderNodeBlackbody:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMixShader
@tags mezclar shader mascara combinar
Mezcla dos shaders por el factor: 0 solo el primero, 1 solo el segundo. La energía total se conserva.
in Fac: Cuánto del segundo shader: conecta una máscara (textura, Fresnel, Peso de capa).
in Shader: El shader usado donde el factor es 0.
in Shader_001: El shader usado donde el factor es 1.
out Shader: La mezcla.
@example ShaderNodeLayerWeight:Fresnel > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAddShader
@tags sumar shader anadir
Suma dos shaders: la luz de los dos junta (puede pasar de 1: úsalo para sumar emisión a un material).
in Shader: El primer shader.
in Shader_001: El segundo shader.
out Shader: La suma.
@example ShaderNodeBsdfDiffuse:BSDF > ShaderNodeAddShader:Shader; ShaderNodeEmission:Emission > ShaderNodeAddShader:Shader_001; ShaderNodeAddShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumePrincipled
@tags volumen principled humo niebla fuego cuerpo negro
El volumen de uso general: dispersión, absorción, emisión y el brillo de cuerpo negro (fuego) en un nodo, para humo y niebla.
in Color: El color de la dispersión (el color del humo iluminado).
in Density: Cuánto medio hay por metro: 1 es una niebla densa; conecta la rejilla density de un objeto Volumen.
in Blackbody Intensity: Cuánto de la temperatura se vuelve luz de cuerpo negro (fuego).
in Blackbody Tint: Tiñe la luz del cuerpo negro.
in Temperature: La temperatura del cuerpo negro en Kelvin (1000 naranja oscuro, 6500 blanco).
@example ShaderNodeVolumePrincipled:Volume > ShaderNodeOutputMaterial:Volume

@node ShaderNodeVolumeAbsorption
@tags absorcion volumen vidrio de color liquido
Un medio que solo absorbe luz (no dispersa): líquidos y vidrios gruesos de color. Úsalo con un vidrio en la Superficie.
in Color: El color que queda tras la absorción.
@example ShaderNodeVolumeAbsorption:Volume > ShaderNodeOutputMaterial:Volume; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumeScatter
@tags dispersion volumen niebla bruma
Un medio que dispersa la luz (niebla, polvo, nubes): los rayos de luz se hacen visibles.
in Color: El color de la luz dispersada.
@example ShaderNodeVolumeScatter:Volume > ShaderNodeOutputMaterial:Volume

@node ShaderNodeBsdfHairPrincipled
@tags hair pelo cabello principled chiang huang melanina pelaje
El shader físico de pelo y pelaje (modelos Chiang y Huang de Cycles): reflexión, transmisión y reflexión secundaria por la hebra.
prop Modelo: Chiang (fibra redonda, el clásico) o Huang (fibra elíptica, con el campo cercano; bueno para pelaje de animal).
prop Parametrização: Cómo se define el color: Coloración directa (el Color), Concentración de melanina (pelo natural) o Coeficiente de absorción.
in Color: El color del pelo (en la coloración directa).
in Melanin: Cuánta melanina: 0 rubio platino, 0,5 castaño claro, 1 negro.
in Melanin Redness: La proporción de feomelanina: vuelve el pelo pelirrojo.
in Tint: Un color aplicado encima (pelo teñido).
in Absorption Coefficient: La absorción por canal (en la parametrización por absorción).
in Aspect Ratio: La proporción de la sección elíptica (Huang): 1 es redonda.
in Roughness: La rugosidad a lo largo de la hebra (la dispersión de los reflejos).
in Radial Roughness: La rugosidad alrededor de la hebra.
in Coat: Un recubrimiento que hace el pelaje más brillante (pelaje de animal).
in IOR: El índice de refracción de la fibra (1,55 para el pelo humano).
in Offset: La inclinación de las cutículas: desplaza los reflejos a lo largo de la hebra.
in Random Color: Variación de la melanina entre las hebras.
in Random Roughness: Variación de la rugosidad entre las hebras.
in Random: El número aleatorio por hebra (sin conexión, el de la propia hebra).
in R lobe: La fuerza de la reflexión primaria (el brillo blanco).
in TT lobe: La fuerza de la transmisión (luz que atraviesa la hebra).
in TRT lobe: La fuerza de la reflexión secundaria (el brillo de color).
@example ShaderNodeBsdfHairPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfHair
@tags hair pelo kajiya simple
El shader de pelo simple (Kajiya-Kay de Blender): reflexión o transmisión a lo largo de la hebra, más barato y menos físico.
prop Componente: Reflexión (el brillo de la hebra) o Transmisión (luz que la atraviesa).
in Offset: Desplaza el brillo a lo largo de la hebra.
in RoughnessU: La rugosidad a lo largo de la hebra.
in RoughnessV: La rugosidad alrededor de la hebra.
in Tangent: La dirección de la hebra (sin conexión: la de la propia hebra).
@example ShaderNodeBsdfHair:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBsdfHairToon
@tags hair toon anime estilizado cel franjas brillo anillo
Pelo estilizado (anime, cel shading), de Tlender: franjas de color de la raíz a la punta, dos brillos en anillo desplazados a lo largo de la hebra y un borde iluminado.
in Root Color: El color en la raíz.
in Tip Color: El color en la punta.
in Gradient: Qué tan rápido pasa el color de la raíz a la punta.
in Bands: Cuántas franjas de luz y sombra (cel shading).
in Softness: La suavidad entre las franjas.
in Highlight Color: El color del brillo principal (el anillo).
in Highlight Shift: Desplaza el anillo a lo largo de la hebra.
in Highlight Width: El ancho del anillo.
in Secondary Color: El color del segundo brillo.
in Secondary Shift: Desplaza el segundo brillo.
in Secondary Width: El ancho del segundo brillo.
in Rim Color: El color del borde iluminado.
in Rim Strength: La intensidad del borde.
in Rim Width: El ancho del borde.
> Solo de Tlender: no va al .blend.
@example ShaderNodeHairInfo:Random > TlShaderNodeBsdfHairToon:Gradient; TlShaderNodeBsdfHairToon:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeVolumeFire
@tags fuego llama volumen humo cuerpo negro
El volumen de fuego de Tlender: densidad y color del humo y la llama por la temperatura (cuerpo negro), leyendo las rejillas de un objeto Volumen.
prop Cor do fogo: La paleta de la llama: Natural, Caliente, Explosión, Azul, Verde o Morado.
in Smoke Color: El color del humo.
in Flame Strength: La intensidad de la luz de la llama.
in Flame Tint: Tiñe la llama.
in Temperature Min: La temperatura donde empieza la llama (oscura).
in Temperature Max: La temperatura de la llama más clara.
in Smoke Glow: El brillo del humo caliente, cerca del fuego.
> Solo de Tlender: no va al .blend.
in Smoke Shadow: Cuánto oscurece el humo y hace sombra (absorción gris por la densidad); 0 deja el humo solo claro.
in Smoke Ambient: Luz propia del humo, en su color: muestra el humo en escenas oscuras.
in Smoke From Heat: Convierte el aire caliente en humo sobre las llamas (la cuadrícula de temperatura suma densidad).
@example TlShaderNodeVolumeFire:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeVolumeSmoke
@tags humo volumen vapor nube
El volumen de humo de Tlender: los mismos controles del Fuego, ajustados para humo sin llama (vapor, chimenea).
prop Cor do fogo: La paleta si el humo tiene llama.
in Smoke Color: El color del humo.
in Flame Strength: La intensidad de la llama (0 en el humo).
in Flame Tint: Tiñe la llama.
in Temperature Min: La temperatura donde empieza la llama.
in Temperature Max: La temperatura de la llama más clara.
in Smoke Glow: El brillo del humo caliente.
> Solo de Tlender: no va al .blend.
in Smoke Shadow: Cuánto oscurece el humo y hace sombra (absorción gris por la densidad); 0 deja el humo solo claro.
in Smoke Ambient: Luz propia del humo, en su color: muestra el humo en escenas oscuras.
in Smoke From Heat: Convierte el aire caliente en humo (la cuadrícula de temperatura suma densidad).
@example TlShaderNodeVolumeSmoke:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeVolumeExplosion
@tags explosion volumen fuego humo
El volumen de explosión de Tlender: humo oscuro y denso y una llama fuerte y caliente.
prop Cor do fogo: La paleta de la llama (Explosión por defecto).
in Smoke Color: El color del humo.
in Flame Strength: La intensidad de la llama.
in Flame Tint: Tiñe la llama.
in Temperature Min: La temperatura donde empieza la llama.
in Temperature Max: La temperatura de la llama más clara.
in Smoke Glow: El brillo del humo caliente.
> Solo de Tlender: no va al .blend.
in Smoke Shadow: Cuánto oscurece el humo y hace sombra (absorción gris por la densidad); 0 deja el humo solo claro.
in Smoke Ambient: Luz propia del humo, en su color: muestra el humo en escenas oscuras.
in Smoke From Heat: Convierte el aire caliente en humo sobre la bola de fuego (la cuadrícula de temperatura suma densidad).
@example TlShaderNodeVolumeExplosion:Volume > ShaderNodeOutputMaterial:Volume

# ---------------------------------------------------------------- Shader: Textura

@node ShaderNodeTexImage
@tags textura de imagen png jpg exr foto mapa udim video
Lee una imagen (PNG, JPEG, EXR, HDR, vídeo, secuencia o UDIM) por las coordenadas, en general el mapa UV.
prop Interpolação: Lineal (suave entre píxeles) o Más cercano (píxeles duros, para pixel art).
prop Extensão: Fuera del cuadrado 0–1: Repetir (en mosaico), Extender (repite el borde), Recortar (transparente) o Espejar.
prop Modo do alfa: Cómo se trata el alfa del archivo: Directo, Premultiplicado, Canales empaquetados (el alfa es un dato) o Ninguno.
in Vector: Las coordenadas de la imagen; sin conexión, el mapa UV.
out Color: El color del píxel.
out Alpha: El alfa del píxel.
- El campo de la imagen tiene la flecha con las imágenes de la escena, Nueva y Abrir.
- Mapas de normal, rugosidad y máscaras: espacio de color Non-Color.
@example ShaderNodeTexCoord:UV > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexImage:Vector; ShaderNodeTexImage:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexEnvironment
@tags entorno hdri mundo cielo panorama equirrectangular
Lee una imagen panorámica (HDRI) por la dirección: el cielo y la luz del Mundo.
prop Interpolação: Lineal, Más cercano, Cúbica o Inteligente (las dos últimas se leen como Lineal).
prop Projeção: Equirrectangular (latitud-longitud, la común) o Bola espejada.
in Vector: La dirección; sin conexión, la del rayo que salió de la escena. Gira el cielo con un Mapeo.
out Color: El color en la dirección.
out Alpha: El alfa en la dirección.
@example ShaderNodeTexEnvironment:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node ShaderNodeTexNoise
@tags ruido perlin fbm nubes suciedad procedural
Ruido Perlin fractal: variación suave y orgánica para suciedad, nubes, rugosidad y para deformar otras texturas.
prop Normalizar: Mantiene el resultado entre 0 y 1 con cualquier Detalle.
in Detail: Cuántas octavas: 0 es un ruido liso, 15 tiene detalle fino.
in Roughness: Cuánto pesa cada octava fina: mayor hace el ruido más granulado.
in Lacunarity: Cuánto crece la escala de una octava a la siguiente.
in Distortion: Deforma el ruido con otro ruido (aspecto de líquido, mármol).
out Fac: El ruido en gris.
out Color: Ruido independiente en cada canal (color).
prop Dimensões: En cuántas dimensiones se lee el ruido: 1D (solo W), 2D (X e Y), 3D (el predeterminado) o 4D (el vector y W).
in W: La cuarta coordenada (1D y 4D): animar W hace que el ruido cambie en su sitio, sin deslizarse por la superficie.
in Offset: Desplaza el nivel de las crestas en los tipos Multifractal híbrido, Crestas y Terreno heterogéneo.
in Gain: La ganancia de las octavas en Multifractal híbrido y Crestas: más alto refuerza el detalle fino.
@example ShaderNodeTexNoise:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexVoronoi
@tags voronoi celdas worley piedras escamas
Celdas de Voronoi (Worley): la distancia a la celda más cercana, con color y posición por celda. Piedras, escamas, grietas, burbujas.
prop Característica: F1 (la celda más cercana) o F2 (la segunda más cercana: bordes entre celdas).
prop Métrica: Cómo se mide la distancia: Euclidiana (redonda), Manhattan (rombos) o Chebychev (cuadrados).
out Distance: La distancia al punto de la celda: 0 en el centro.
out Color: Un color aleatorio por celda.
out Position: La posición del punto de la celda.
@example ShaderNodeTexVoronoi:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexChecker
@tags ajedrez cuadriculado tablero prueba
Un ajedrez de dos colores, para probar UVs y escalas.
in Color1: El color de una de las casillas.
in Color2: El color de la otra.
out Color: El color del ajedrez.
out Fac: 1 en una casilla, 0 en la otra (una máscara).
@example ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexGradient
@tags degradado gradiente rampa radial esferico
Un degradado que va de 0 a 1 a lo largo de las coordenadas (lineal, radial, esférico...), para degradados y máscaras.
prop Tipo: La forma: Lineal, Cuadrático, Suavizado, Diagonal, Esférico, Esfera cuadrática o Radial.
out Color: El degradado en gris.
out Fac: El degradado (0 a 1).
@example ShaderNodeTexGradient:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexWave
@tags ondas franjas anillos madera rayas
Franjas o anillos senoidales, con distorsión por ruido: madera, rayas, ondas.
prop Tipo: Franjas (rectas) o Anillos (círculos).
prop Direção: El eje de las franjas o anillos.
prop Perfil: La forma de la onda: Seno, Sierra o Triángulo.
in Detail Scale: La escala del ruido de la distorsión.
in Detail Roughness: La rugosidad del ruido de la distorsión.
in Phase Offset: Desplaza las ondas (anímalo para que se muevan).
out Color: Las ondas en gris.
out Fac: Las ondas (0 a 1).
@example ShaderNodeTexWave:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexWhiteNoise
@tags ruido blanco aleatorio por cara
Un número aleatorio por punto de entrada, sin continuidad: con coordenadas por celda o por objeto se vuelve un color aleatorio por elemento.
out Value: Un número de 0 a 1.
out Color: Un color aleatorio.
@example ShaderNodeObjectInfo:Location > ShaderNodeTexWhiteNoise:Vector; ShaderNodeTexWhiteNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexBrick
@tags ladrillos pared albanileria mortero
Ladrillos con mortero e hileras desplazadas, como el de Blender.
prop Frequência do deslocamento: Cada cuántas hileras se repite el desplazamiento.
prop Frequência do achatamento: Cada cuántas hileras se repite el aplastamiento.
in Color1: Un color de los ladrillos.
in Color2: El otro color (cada ladrillo queda entre los dos).
in Mortar: El color del mortero.
in Mortar Size: El ancho del mortero.
in Mortar Smooth: Suaviza el borde entre ladrillo y mortero.
in Bias: Lleva el color de los ladrillos hacia el Color 1 (negativo) o el Color 2 (positivo).
in Brick Width: El ancho del ladrillo.
in Row Height: La altura de la hilera.
in Offset: El desplazamiento de las hileras (0,5 = medio ladrillo).
in Squash: Aplasta los ladrillos de las hileras elegidas por la frecuencia.
out Color: El color de ladrillos y mortero.
out Fac: 1 en el mortero, 0 en los ladrillos (una máscara).
@example ShaderNodeTexBrick:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexMagic
@tags magica psicodelica interferencia
Un patrón psicodélico de interferencia (el Magic de Blender): telas estampadas, efectos abstractos.
prop Profundidade: Cuántas iteraciones: más da un patrón más complejo.
out Color: El color del patrón.
out Fac: El patrón en gris.
@example ShaderNodeTexMagic:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexWeave
@tags trama tela hilos urdimbre sarga raso tafetan
La trama de una tela (de Tlender): hilos redondos que suben y bajan, con fibras torcidas y color por hilo.
prop Padrão da trama: Tafetán (uno sobre uno), Sarga (diagonal, vaquero), Raso (hilos largos, brillo) o Cesta.
in Scale: Cuántos hilos por unidad de UV.
in Thread Width: El ancho del hilo (el resto es hueco).
in Warp Color: El color de los hilos de la urdimbre (a lo largo).
in Weft Color: El color de los hilos de la trama (a lo ancho).
in Fibers: Las fibras torcidas dentro del hilo.
in Randomness: La variación de color y altura entre los hilos.
out Color: El color de los hilos.
out Height: La altura (para un Relieve).
out Warp: 1 donde la urdimbre queda encima, 0 donde es la trama.
@example TlShaderNodeTexWeave:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeTexWeave:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexCracks
@tags grietas barro seco tierra hielo craquelado
Grietas entre placas (de Tlender): Voronoi con la distancia exacta al borde y un segundo nivel de grietas finas.
in Width: El ancho de las grietas.
in Detail: Cuánto de las grietas finas aparece dentro de las placas.
in Curl: Cuánto se curvan las placas en los bordes (barro seco).
out Fac: 1 en las grietas, 0 en las placas.
out Height: La altura de las placas (para un Relieve).
out Random: Un número por placa.
out Distance: La distancia a la grieta más cercana.
@example TlShaderNodeTexCracks:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexStones
@tags piedras adoquines grava guijarros mortero
Piedras redondeadas con mortero entre ellas (de Tlender): aceras, muros de piedra, grava.
in Mortar Size: El ancho del mortero.
in Roundness: El redondeo de las piedras.
out Fac: 1 en el mortero, 0 en las piedras.
out Height: La altura (piedras abombadas).
out Random: Un número por piedra.
out Color: Un color por piedra.
@example TlShaderNodeTexStones:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexGrains
@tags granos arena nieve destellos brillo
Granos (de Tlender): arena, nieve, azúcar. La Faceta inclina la normal de cada grano para destellos que parpadean.
in Grain Size: El tamaño del grano dentro de su celda.
out Height: La altura de los granos.
out Random: Un número por grano.
out Facet: Un vector por grano (de -1 a 1): inclina una normal con él para los destellos.
out Gap: 1 en los huecos entre los granos.
@example TlShaderNodeTexGrains:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexOcean
@tags oceano olas mar agua gerstner espuma
Olas de océano (de Tlender): suma de olas direccionales de cresta aguda, con espuma en las crestas.
prop Repetível: Ajusta las olas para que la textura se repita cada 1 / Escala (mosaicos sin costura).
in Direction: La dirección principal de las olas.
in Spread: Cuánto se dispersan las olas alrededor de la dirección.
in Choppiness: Qué tan aguda es la cresta.
in Waves: Cuántas olas se suman (1 a 16).
in Time: El tiempo: anímalo para que el mar se mueva.
out Height: La altura del agua (para un Relieve).
out Foam: La espuma en las crestas.
@example TlShaderNodeTexOcean:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfGlass:Normal; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexFibers
@tags fibras madera vetas corteza pelo
Fibras estiradas en un eje (de Tlender): vetas de madera, corteza, telas gruesas.
in Stretch: Cuánto se estiran las fibras a lo largo del eje.
in Roughness: Cuánto pesan las octavas finas.
out Fac: Las fibras.
out Ridges: Crestas finas entre las fibras.
@example TlShaderNodeTexFibers:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: materiales de simulación (Tlender)

@node TlShaderNodeWater
@tags agua mar lago oceano espuma olas volumen
Agua realista (de Tlender): vidrio con el IOR del agua, olas y ondulaciones en el relieve, espuma en las crestas y absorción por la profundidad.
in Color: El color con que el agua tiñe según la profundidad.
in Density: Qué tan rápido aparece el color con la profundidad.
in Wave Scale: La escala de las olas.
in Wave Height: La altura de las olas en el relieve.
in Ripples: Las ondulaciones finas por encima.
in Wave Direction: La dirección de las olas.
in Foam: Cuánto de las crestas queda con espuma.
in Foam Color: El color de la espuma.
in Foam Mask: Una máscara de espuma (conecta el atributo foam de un líquido).
out Volume: La absorción para la entrada Volumen de la Salida (sin ella, el vidrio tiñe por la longitud del rayo).
@example TlShaderNodeWater:BSDF > ShaderNodeOutputMaterial:Surface; TlShaderNodeWater:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeWaterToon
@tags agua estilizada toon dibujo franjas espuma
Agua estilizada (de Tlender): franjas del color poco profundo al profundo según el ángulo, brillo de Fresnel y espuma de celdas.
in Shallow Color: El color del agua vista de lado (poco profunda).
in Deep Color: El color del agua vista desde arriba (profunda).
in Bands: Cuántas franjas de color.
in Highlight: El brillo en los bordes.
in Foam Color: El color de la espuma.
in Foam: Cuánta espuma.
in Foam Scale: El tamaño de las manchas de espuma.
in Foam Mask: Una máscara de espuma (un atributo).
@example TlShaderNodeWaterToon:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeFabric
@tags tela algodon vaquero seda terciopelo lana ropa
Tela (de Tlender): la trama en el relieve, la pelusa en los bordes y translucidez, con preajustes por tipo.
prop Tipo: Algodón, Vaquero, Seda, Terciopelo o Lana: cambia el patrón de la trama, el brillo y la pelusa.
in Color: El color principal de la tela.
in Secondary Color: El color de los hilos de la trama (en el vaquero, los hilos blancos).
in Weave Scale: La escala de la trama en UV.
in Weave Strength: La fuerza del relieve de la trama.
in Fuzz: La pelusa (brillo aterciopelado en los bordes).
in Translucency: Cuánta luz atraviesa.
@example TlShaderNodeFabric:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSoil
@tags tierra suelo piedrecitas
Tierra (de Tlender): dos colores mezclados por ruido, piedrecitas y humedad.
in Color 2: El segundo color de la tierra.
in Pebbles: Cuánto del suelo tiene piedrecitas.
in Pebble Scale: El tamaño de las piedrecitas.
in Pebble Color: El color de las piedrecitas.
@example ShaderNodeAttribute:Fac > TlShaderNodeSoil:Wetness; TlShaderNodeSoil:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeMud
@tags barro lodo charcos grietas
Barro (de Tlender): mojado con charcos donde hay humedad y agrietado donde se seca.
in Puddles: Cuánto del suelo se vuelve charco.
in Puddle Scale: El tamaño de los charcos.
in Cracks: Las grietas que aparecen a medida que el barro se seca.
in Crack Scale: El tamaño de las placas agrietadas.
@example ShaderNodeAttribute:Fac > TlShaderNodeMud:Wetness; TlShaderNodeMud:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSand
@tags arena playa desierto dunas destellos
Arena (de Tlender): granos con destellos, ondulaciones del viento y humedad.
in Color Variation: La variación de color entre los granos.
in Grain Scale: El tamaño de los granos.
in Sparkle: Cuántos granos destellan.
in Ripples: La fuerza de las ondulaciones del viento.
in Ripple Scale: El tamaño de las ondulaciones.
in Ripple Direction: La dirección de las ondulaciones.
@example TlShaderNodeSand:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSnow
@tags nieve hielo blanco destellos
Nieve (de Tlender): blanca con subsuperficie, granos que destellan y relieve suave.
in Subsurface: Cuánta luz entra en la nieve.
in Subsurface Scale: Hasta dónde viaja la luz dentro de la nieve.
in Sparkle: Cuántos granos destellan.
in Grain Scale: El tamaño de los granos.
@example TlShaderNodeSnow:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeIce
@tags hielo congelado escarcha grietas
Hielo (de Tlender): vidrio con el IOR del hielo, escarcha mate y grietas internas.
in Frost: La escarcha (capa mate y blanca).
in Cracks: Las grietas en el hielo.
@example TlShaderNodeIce:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeRock
@tags roca piedra estratos grietas
Roca (de Tlender): dos colores, estratos (capas), grietas y relieve fuerte.
in Color 2: El segundo color de la roca.
in Strata: Las capas horizontales.
in Cracks: Las grietas.
@example TlShaderNodeRock:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBark
@tags corteza de arbol tronco madera
Corteza de árbol (de Tlender): fibras estiradas a lo largo del eje con grietas profundas.
prop Eixo: El eje del tronco (las fibras corren a lo largo de él).
in Color 2: El segundo color de la corteza.
in Stretch: Cuánto se estiran las fibras.
in Cracks: La profundidad de las grietas.
@example TlShaderNodeBark:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLeaf
@tags hoja vegetacion nervaduras translucido
Hoja (de Tlender): translucidez de color, nervaduras por la UV y brillo ceroso.
in Translucent Color: El color de la luz que atraviesa la hoja.
in Translucency: Cuánta luz atraviesa.
in Veins: La fuerza de las nervaduras.
in Vein Scale: Cuántas nervaduras.
in Vector: Las coordenadas de las nervaduras (sin conexión, el mapa UV: la hoja necesita la UV de su forma).
@example TlShaderNodeLeaf:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLava
@tags lava magma volcan emision
Lava (de Tlender): costra oscura agrietada con el magma brillando en las grietas (cuerpo negro). Es una luz en la escena.
in Crust Color: El color de la costra fría.
in Temperature: La temperatura del magma (el color del cuerpo negro).
in Heat: Cuánto de la superficie está fundida.
in Strength: La intensidad de la luz del magma.
in Crack Width: El ancho de las grietas.
in Flow: El tiempo del flujo: anímalo para que la lava se mueva.
@example TlShaderNodeLava:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Color

@node ShaderNodeMix
@tags mezclar mix color vector float multiplicar trama superponer
Mezcla dos valores (números, vectores o colores) por el factor, con los modos de fusión de color (Multiplicar, Trama, Superponer...).
prop Tipo de dado: Qué se mezcla: Float, Vector o Color (muestra las entradas de ese tipo).
prop Modo: El modo de fusión de los colores (Mezcla, Añadir, Multiplicar, Trama, Superponer...).
prop Limitar fator: Limita el factor entre 0 y 1.
prop Limitar resultado: Limita el color resultante entre 0 y 1.
in Factor: Cuánto de B entra: 0 solo A, 1 solo B (según el modo).
in A_Float: El primer número.
in B_Float: El segundo número.
in A_Vector: El primer vector.
in B_Vector: El segundo vector.
in A_Color: El color de abajo.
in B_Color: El color de arriba (aplicado según el modo).
out Result_Float: El número mezclado.
out Result_Vector: El vector mezclado.
out Result_Color: El color mezclado.
- En el Compositor, mezcla imágenes píxel a píxel.
@example ShaderNodeTexNoise:Fac > ShaderNodeMix:Factor; ShaderNodeMix:Result_Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeInvert
@tags invertir negativo color
Invierte el color (1 − color), mezclado por el factor.
in Color: El color a invertir.
out Color: El color invertido.
@example ShaderNodeTexNoise:Color > ShaderNodeInvert:Color; ShaderNodeInvert:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeHueSaturation
@tags matiz saturacion valor hsv
Ajusta el matiz, la saturación y el valor de un color.
in Hue: Gira el matiz: 0,5 no cambia; 0 y 1 dan la vuelta entera.
in Saturation: Multiplica la saturación: 1 no cambia, 0 gris.
in Value: Multiplica el brillo: 1 no cambia.
in Color: El color a ajustar.
out Color: El color ajustado.
@example ShaderNodeTexChecker:Color > ShaderNodeHueSaturation:Color; ShaderNodeHueSaturation:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBrightContrast
@tags brillo contraste
Ajusta el brillo (suma) y el contraste (aleja del gris medio).
in Color: El color a ajustar.
in Bright: Suma al brillo.
in Contrast: Aumenta (positivo) o reduce el contraste.
out Color: El color ajustado.
@example ShaderNodeTexNoise:Color > ShaderNodeBrightContrast:Color; ShaderNodeBrightContrast:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeGamma
@tags gamma potencia curva
Eleva el color a una potencia (gamma): valores mayores que 1 oscurecen los tonos medios.
in Color: El color.
in Gamma: El exponente.
out Color: El color con la gamma.
@example ShaderNodeTexGradient:Color > ShaderNodeGamma:Color; ShaderNodeGamma:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGBCurve
@tags curvas rgb ajuste de color tono
Curvas de color por canal (como en un editor de fotos): una curva combinada y una para cada canal R, G y B.
prop Extensão: Fuera de los puntos: Extender horizontal (mantiene el valor del extremo) o Extender extrapolado (continúa la pendiente).
in Color: El color a ajustar.
out Color: El color por las curvas.
@example ShaderNodeTexNoise:Color > ShaderNodeRGBCurve:Color; ShaderNodeRGBCurve:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetness
@tags mojado humedad lluvia agua oscurecer
Moja un material (de Tlender): oscurece y satura el color, alisa la rugosidad y añade un barniz de agua según la humedad.
in Color: El color seco del material.
in Roughness: La rugosidad seca.
in Wetness: La humedad (0 seco, 1 empapado): conecta el atributo wetness.
in Porosity: Cuánto absorbe agua el material (lo poroso oscurece más).
out Color: El color mojado.
out Roughness: La rugosidad mojada.
out Coat: El peso del barniz de agua (conéctalo al Peso de la capa).
@example TlShaderNodeWetness:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetness:Roughness > ShaderNodeBsdfPrincipled:Roughness; TlShaderNodeWetness:Coat > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Vector

@node ShaderNodeMapping
@tags mapeo mover girar escalar coordenadas textura
Mueve, gira y escala coordenadas: coloca y repite una textura.
prop Tipo: Punto (mueve, gira y escala), Textura (el inverso: mueve la textura), Vector (sin mover) o Normal.
in Vector: Las coordenadas de entrada (de unas Coordenadas de textura).
in Location: El desplazamiento.
in Rotation: La rotación en grados en cada eje.
in Scale: La escala en cada eje: 2 repite la textura 2 veces.
out Vector: Las coordenadas transformadas: conéctalas al Vector de una textura.
@example ShaderNodeTexCoord:Generated > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexChecker:Vector; ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBump
@tags relieve bump altura normal detalle
Convierte una altura (textura en gris) en una normal con relieve, sin cambiar la geometría.
prop Inverter: Invierte el relieve (lo que subía se hunde).
in Strength: La fuerza del relieve.
in Distance: La escala de la altura en unidades del mundo.
in Height: La altura (una textura en gris).
in Filter Width: La distancia de las muestras en píxeles (Blender 4.1+).
out Normal: La normal con relieve: conéctala a la Normal de un shader.
@example ShaderNodeTexNoise:Fac > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeNormalMap
@tags mapa normal normal map textura azul tangente directx opengl
Convierte el color de una textura de normales (azulada) en una normal de sombreado.
prop Espaço: Espacio tangente (el común, sigue la UV), del objeto, del mundo o los de Blender.
prop Convenção: OpenGL (verde hacia arriba, la de Blender) o DirectX (verde hacia abajo, Unreal/Substance).
in Strength: La fuerza del relieve.
in Color: El color de la textura de normales (imagen en Non-Color).
@example ShaderNodeTexImage:Color > ShaderNodeNormalMap:Color; ShaderNodeNormalMap:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeDisplacement
@tags desplazamiento altura displacement
Desplaza la superficie por la altura a lo largo de la normal. En Tlender (como el "Solo relieve" de Blender) se vuelve la normal de sombreado de todo el material.
prop Espaço: Del objeto (sigue la escala del objeto) o del mundo.
in Height: La altura (una textura).
in Midlevel: La altura que no desplaza (0,5 para texturas de 0 a 1).
in Scale: Multiplica el desplazamiento.
out Displacement: El desplazamiento: conéctalo al Desplazamiento de la Salida de material.
@example ShaderNodeTexNoise:Fac > ShaderNodeDisplacement:Height; ShaderNodeDisplacement:Displacement > ShaderNodeOutputMaterial:Displacement; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorDisplacement
@tags desplazamiento vectorial vector displacement
Desplaza por un vector (una textura de desplazamiento vectorial), en espacio tangente, del objeto o del mundo.
prop Espaço: El espacio del vector de la textura.
in Vector: El vector de desplazamiento (una imagen).
in Midlevel: El valor que no desplaza.
in Scale: Multiplica el desplazamiento.
out Displacement: El desplazamiento: conéctalo al Desplazamiento de la Salida de material.
@example ShaderNodeTexImage:Color > ShaderNodeVectorDisplacement:Vector; ShaderNodeVectorDisplacement:Displacement > ShaderNodeOutputMaterial:Displacement

@node ShaderNodeNormal
@tags normal direccion producto escalar
Una dirección elegida en el nodo y su producto escalar con la normal de entrada (luz falsa, máscaras por dirección).
in Normal: La normal comparada con la dirección.
out Normal: La dirección elegida.
out Dot: El producto escalar: 1 cuando la normal apunta a la dirección, −1 al contrario.
@example ShaderNodeNormal:Dot > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorRotate
@tags rotacion vectorial girar vector
Gira un vector alrededor de un centro: por eje y ángulo, por un eje X/Y/Z o por Euler.
prop Tipo: Eje y ángulo, Eje X, Eje Y, Eje Z o Euler XYZ.
prop Inverter: Gira en sentido contrario.
in Vector: El vector a girar.
in Center: El punto alrededor del cual gira.
in Axis: El eje (en el tipo Eje y ángulo).
in Angle: El ángulo.
in Rotation: Las rotaciones en X, Y y Z (en el tipo Euler).
out Vector: El vector girado.
@example ShaderNodeTexCoord:Object > ShaderNodeVectorRotate:Vector; ShaderNodeVectorRotate:Vector > ShaderNodeTexWave:Vector; ShaderNodeTexWave:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorCurve
@tags curvas vectoriales curva por eje
Pasa cada componente de un vector por una curva (X, Y y Z).
prop Extensão: Fuera de los puntos: Extender horizontal o Extender extrapolado.
in Vector: El vector.
out Vector: El vector por las curvas.
@example ShaderNodeTexCoord:Generated > ShaderNodeVectorCurve:Vector; ShaderNodeVectorCurve:Vector > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Convertidor

@node ShaderNodeValToRGB
@tags rampa de color color ramp degradado mapa de colores
Convierte un número de 0 a 1 en un color por una rampa de paradas editables: colorea máscaras y ruidos.
prop Interpolação: Entre las paradas: Lineal, Suave, Constante (franjas duras), B-Spline o Cardinal.
in Fac: La posición en la rampa (0 a 1).
out Color: El color de la rampa en esa posición.
out Alpha: El alfa de la rampa en esa posición.
- Haz clic en la franja para elegir una parada; arrastra para moverla; Ctrl+clic añade una.
@example ShaderNodeTexVoronoi:Distance > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMath
@tags matematicas sumar multiplicar potencia seno minimo maximo comparar
Una operación matemática con números (sumar, multiplicar, potencia, seno, mínimo, comparar...): la navaja suiza de los materiales.
prop Operação: La operación; algunas usan solo el primer valor, otras el tercero (Multiplicar y sumar, Comparar, Ajustar...).
prop Limitar: Limita el resultado entre 0 y 1.
in Value: El primer valor.
in Value_001: El segundo valor.
in Value_002: El tercer valor (solo en algunas operaciones).
out Value: El resultado.
- En el Compositor, calcula en cada píxel.
@example ShaderNodeTexNoise:Fac > ShaderNodeMath:Value; ShaderNodeMath:Value > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorMath
@tags matematicas vectoriales producto vectorial normalizar distancia
Una operación con vectores (sumar, producto escalar y vectorial, normalizar, distancia, reflejar...).
prop Operação: La operación; las que dan un número (longitud, distancia, producto escalar) salen en Valor.
in Vector: El primer vector.
in Vector_001: El segundo vector.
in Vector_002: El tercer vector (Multiplicar y sumar, Ajustar...).
in Scale: El escalar (en la operación Escalar).
out Vector: El vector resultante.
out Value: El número resultante (longitud, distancia, producto escalar).
@example ShaderNodeTexCoord:Object > ShaderNodeVectorMath:Vector; ShaderNodeVectorMath:Value > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMapRange
@tags mapear rango reasignar normalizar escalones smoothstep
Lleva un valor de un intervalo a otro (De mín./máx. a A mín./máx.), con interpolación lineal, en escalones o suave.
prop Interpolação: Lineal, En escalones (por Escalones), Smooth step o Smoother step.
prop Limitar: Limita el resultado al intervalo de salida.
in Value: El valor de entrada.
in From Min: El inicio del intervalo de entrada.
in From Max: El fin del intervalo de entrada.
in To Min: El valor de salida en el inicio.
in To Max: El valor de salida en el fin.
in Steps: Cuántos escalones (en la interpolación En escalones).
out Result: El valor reasignado.
@example ShaderNodeTexNoise:Fac > ShaderNodeMapRange:Value; ShaderNodeMapRange:Result > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeClamp
@tags limitar clamp minimo maximo
Limita un valor entre un mínimo y un máximo.
prop Tipo: Mín Máx (limita) o Intervalo (acepta un mínimo mayor que el máximo, intercambiando los dos).
in Value: El valor.
in Min: El mínimo.
in Max: El máximo.
out Result: El valor limitado.
@example ShaderNodeTexNoise:Fac > ShaderNodeClamp:Value; ShaderNodeClamp:Result > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSeparateXYZ
@tags separar xyz componentes
Separa un vector en X, Y y Z.
in Vector: El vector.
out X: El componente X.
out Y: El componente Y.
out Z: El componente Z.
@example ShaderNodeTexCoord:Generated > ShaderNodeSeparateXYZ:Vector; ShaderNodeSeparateXYZ:Z > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeCombineXYZ
@tags combinar xyz vector
Junta tres números en un vector.
out Vector: El vector (X, Y, Z).
@example ShaderNodeValue:Value > ShaderNodeCombineXYZ:X; ShaderNodeCombineXYZ:Vector > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSeparateColor
@tags separar color canales rgb hsv hsl
Separa un color en tres canales: RGB, HSV o HSL.
prop Modo: RGB (rojo, verde, azul), HSV (matiz, saturación, valor) o HSL.
in Color: El color.
out Red: El 1.er canal (rojo; matiz en HSV/HSL).
out Green: El 2.º canal (verde; saturación).
out Blue: El 3.er canal (azul; valor o luminosidad).
- Úsalo con texturas empaquetadas (ORM: oclusión, rugosidad y metálico en R, G y B).
@example ShaderNodeTexImage:Color > ShaderNodeSeparateColor:Color; ShaderNodeSeparateColor:Green > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeSeparateColor:Blue > ShaderNodeBsdfPrincipled:Metallic; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeCombineColor
@tags combinar color canales rgb hsv
Junta tres canales en un color (RGB, HSV o HSL).
prop Modo: RGB, HSV o HSL.
in Red: El 1.er canal (rojo; matiz en HSV/HSL).
in Green: El 2.º canal (verde; saturación).
in Blue: El 3.er canal (azul; valor o luminosidad).
out Color: El color.
@example ShaderNodeTexNoise:Fac > ShaderNodeCombineColor:Red; ShaderNodeCombineColor:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGBToBW
@tags rgb a blanco y negro gris luminancia
Convierte un color en gris por la luminancia.
in Color: El color.
out Val: El gris (la luminancia).
@example ShaderNodeTexImage:Color > ShaderNodeRGBToBW:Color; ShaderNodeRGBToBW:Val > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBlackbody
@tags cuerpo negro temperatura kelvin luz fuego
El color de la luz de un cuerpo negro por la temperatura en Kelvin: 1500 vela, 3000 bombilla cálida, 6500 luz del día.
out Color: El color (con luminancia 1).
@example ShaderNodeBlackbody:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeFloatCurve
@tags curva de valor curva float
Pasa un número por una curva editable.
prop Extensão: Fuera de los puntos: Extender horizontal o Extender extrapolado.
in Factor: Cuánto de la curva se aplica.
in Value: El valor de entrada.
out Value: El valor por la curva.
@example ShaderNodeTexNoise:Fac > ShaderNodeFloatCurve:Value; ShaderNodeFloatCurve:Value > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Salida y Mundo

@node ShaderNodeOutputMaterial
@tags salida de material output superficie volumen desplazamiento
El final del árbol del material: lo que llega aquí es lo que se renderiza.
in Surface: El shader de la superficie.
in Volume: El shader del volumen dentro de la malla (humo, absorción del vidrio de color).
in Displacement: El desplazamiento (en Tlender se vuelve relieve de sombreado).
in Thickness: El grosor del objeto (de EEVEE; guardado para el .blend).
@example ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSubsurfaceScattering
@tags subsuperficie sss piel cera marmol leche jade bssrdf
Dispersión subsuperficial sola: la luz entra en la superficie, viaja por dentro y sale en otro punto (piel, cera, mármol, leche). El Principled hace lo mismo con el Peso de subsuperficie.
prop Método: Random Walk (el predeterminado: sigue la luz dentro de la malla), Random Walk (Skin) (para piel) o Christensen-Burley (dispersión más corta y suave).
in Color: El color del material después de la dispersión.
in Scale: Multiplica el Radio: el tamaño de la dispersión en metros.
in Radius: Hasta dónde viaja la luz por dentro en cada canal (R, G, B): en la piel el rojo llega más lejos.
in IOR: El índice de refracción en la entrada de la luz (solo en Random Walk (Skin)).
in Roughness: La rugosidad de la superficie por donde entra la luz.
in Anisotropy: La dirección de la dispersión dentro del material: positivo sigue hacia adelante.
out BSSRDF: El shader de subsuperficie: conéctalo a la Superficie de la Salida de material o a un Mezclar shader.
- La malla debe ser cerrada y tener grosor; el radio está en metros, así que la escala del objeto importa.
@example ShaderNodeSubsurfaceScattering:BSSRDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetLayer
@tags mojado agua lluvia capa humedad
Capa mojada (solo de Tlender): pone una versión mojada del material encima donde hay humedad. Es lo que el modificador Capa mojada conecta a la salida del material.
in Shader: El material seco.
in Wet Shader: Un material propio para la parte mojada; sin conexión, el seco oscurecido y liso.
in Wetness: La humedad (0 seco, 1 empapado); sin conexión, el atributo "wetness" de la malla.
in Strength: Cuánto vale la capa.
in Darken: Cuánto se oscurece el color mojado.
in Roughness: La rugosidad del agua encima.
in Tint: Tiñe la parte mojada.
in Edge: El ancho de la transición suave entre seco y mojado.
in Noise: Cuánto un ruido rompe ese borde.
in Noise Scale: La escala de ese ruido.
in Vector: Las coordenadas del ruido (sin conexión, las del objeto).
out Shader: El material con la capa: conéctalo a la Superficie de la Salida de material.
> Solo de Tlender: no va al .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeWetLayer:Shader; TlShaderNodeWetLayer:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBurnLayer
@tags quemado quemar fuego carbon brasa papel
Quemado (solo de Tlender): carbón, borde chamuscado, brasa que brilla y, en el modo Consumir, el agujero transparente, encima del material. Es lo que el modificador Quemar conecta a la salida del material.
in Shader: El material antes de quemarse.
in Char: Cuánto se volvió carbón el punto (sin conexión, el atributo "char").
in Ember: La brasa, la parte que brilla (sin conexión, el atributo "ember").
in Burn: Cuánto se consumió: 1 se vuelve un agujero transparente (sin conexión, el atributo "burn").
in Char Color: El color del carbón.
in Scorch Color: El color del borde chamuscado, antes del carbón.
in Char Roughness: La rugosidad del carbón.
in Ember Temperature: La temperatura de la brasa en Kelvin (el color sale del cuerpo negro).
in Ember Strength: La intensidad de la luz de la brasa.
in Edge Noise: Cuánto un ruido rompe el borde de la quemadura.
in Noise Scale: La escala de ese ruido.
in Vector: Las coordenadas del ruido (sin conexión, las del objeto).
out Shader: El material quemado: conéctalo a la Superficie de la Salida de material.
> Solo de Tlender: no va al .blend.
@example TlShaderNodeBurnInfo:Char > TlShaderNodeBurnLayer:Char; ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeBurnLayer:Shader; TlShaderNodeBurnLayer:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBurnInfo
@tags quemado quemar carbon brasa humedad atributos
Los atributos que el modificador Quemar graba en la malla, para armar tu propio material de quemadura.
out Char: Cuánto se volvió carbón el punto (0 a 1).
out Ember: La brasa: cuánto brilla todavía el punto (0 a 1).
out Burn: Cuánto se consumió el punto (0 a 1).
out Temperature: La temperatura del punto en Kelvin.
out Wetness: La humedad del punto (atributo "wetness"), del líquido o de la capa mojada.
> Solo de Tlender.
@example TlShaderNodeBurnInfo:Ember > ShaderNodeEmission:Strength; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexSky
@tags cielo sol atmosfera mundo azul nishita
El cielo de Blender: el color del cielo por la atmósfera (Rayleigh, Mie y ozono) con el disco del sol, para el Fondo del Mundo.
prop Tipo do céu: Dispersión simple o múltiple (la predeterminada de Blender 5); Preetham y Hosek / Wilkie pasan a múltiple.
in Sun Disc: Muestra el disco del sol en el cielo.
in Sun Size: El diámetro angular del sol.
in Sun Intensity: Multiplica el brillo del sol.
in Sun Elevation: La altura del sol sobre el horizonte (debajo de 0: noche).
in Sun Rotation: La dirección del sol alrededor del eje Z.
in Altitude: La altitud de quien mira, en metros.
in Air: La densidad del aire (Rayleigh): el azul del cielo.
in Aerosol Density: La densidad de polvo y bruma (Mie): el halo alrededor del sol.
in Ozone: La densidad del ozono: el azul del cielo en el crepúsculo.
in Turbidity: La turbidez del aire (solo en los modelos antiguos).
in Ground Albedo: El color que refleja el suelo (solo en los modelos antiguos).
out Color: El color del cielo en la dirección del rayo: conéctalo al Color del Fondo.
- El brillo es físico: con el sol alto, baja la exposición de la escena.
@example ShaderNodeTexSky:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node TlShaderNodeSky
@tags cielo sol luna estrellas nubes dia noche hora mundo
El cielo completo de Tlender: atmósfera, sol, luna, estrellas y nubes volumétricas, con la hora del día y el viento. Los ajustes preestablecidos están en la pestaña Mundo > Cielo.
prop Espalhamento: Simple o Múltiple (más luz en el cielo y en el horizonte).
prop Posição do sol: Manual (Elevación y Rotación), Hora del día (por la hora, el día del año y la latitud) u Objeto (sigue una luz Sol de la escena).
prop Qualidade das nuvens: De Baja a Ultra: más pasos en las nubes y más tiempo para hornear el cielo.
in Sun Elevation: La altura del sol sobre el horizonte (en el modo Manual).
in Sun Rotation: La dirección del sol alrededor del eje Z (en el modo Manual).
in Time of Day: La hora (0 a 24) en el modo Hora del día.
in Day of Year: El día del año (1 a 365): la altura del sol cambia con las estaciones.
in Latitude: La latitud del lugar (São Paulo: −23,55°).
in North: La dirección del norte alrededor del eje Z.
in Time Speed: Cuántas horas pasan por segundo de animación (0: quieto).
in Sun Disc: Muestra el disco del sol.
in Sun Size: El diámetro angular del sol.
in Sun Intensity: Multiplica el brillo del sol.
in Altitude: La altitud de quien mira, en metros.
in Air: La densidad del aire (Rayleigh): el azul del cielo.
in Aerosol Density: La densidad de polvo y bruma (Mie): el halo alrededor del sol.
in Ozone: La densidad del ozono: el azul del cielo en el crepúsculo.
in Moon: Muestra la luna.
in Moon Phase: La fase de la luna (0 nueva, 0,5 llena, 1 nueva otra vez).
in Moon Size: El diámetro angular de la luna.
in Moon Intensity: El brillo de la luna.
in Stars: El brillo de las estrellas (solo aparecen de noche).
in Star Density: Cuántas estrellas.
in Night Brightness: El brillo del cielo de noche.
in Clouds: Activa las nubes volumétricas.
in Coverage: Cuánto del cielo cubren las nubes.
in Cloud Density: La densidad de las nubes: más alta las vuelve más oscuras y opacas.
in Cloud Altitude: La altura de la base de las nubes, en metros.
in Cloud Thickness: El grosor de la capa de nubes, en metros.
in Cloud Scale: El tamaño de las formas de las nubes.
in Cloud Detail: El detalle fino de los bordes de las nubes.
in Wind Direction: Hacia dónde lleva el viento las nubes.
in Wind Speed: La velocidad del viento: las nubes se mueven con la animación.
in Cloud Albedo: Lo blancas que son las nubes (cuánta luz dispersan).
out Color: El color del cielo en la dirección del rayo: conéctalo al Color del Fondo.
- El cielo se hornea en una imagen y se rehace solo cuando cambia un ajuste; con viento, en cada fotograma reproducido.
> Solo de Tlender: la Textura de cielo es la equivalente de Blender.
@example TlShaderNodeSky:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node TlShaderNodeRainInfo
@tags lluvia mojado charco agua gotera escurrir
Lo que la lluvia de la escena (pestaña Mundo > Lluvia) dice de este punto: si está mojado, si hay charco, agua que corre y si la lluvia llega hasta él.
in Normal: La normal usada en las ondas de los charcos (sin conexión, la de la superficie).
out Wetness: Cuánto está mojado el punto (0 a 1), contando el tiempo para mojarse.
out Puddle: El charco de agua en el punto (donde el agua se junta).
out Flow: Cuánta agua corre por ahí (cuesta abajo, bordes de techos).
out Streaks: Hilos de agua que escurren en rampas y paredes.
out Exposed: 1 donde cae la lluvia, 0 bajo un techo.
out Normal: La normal con las ondas de las gotas en los charcos.
> Solo de Tlender.
@example TlShaderNodeRainInfo:Puddle > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetSurface
@tags mojado lluvia agua charco recubrimiento
Superficie mojada: convierte el color, la rugosidad y la normal secos en los mojados por la lluvia (más oscuros, lisos y con una película de agua), para conectar a un Principled.
in Color: El color seco.
in Roughness: La rugosidad seca.
in Normal: La normal seca (sin conexión, la de la superficie).
in Porosity: Cuánta agua absorbe el material: lo poroso se oscurece más (hormigón, tierra).
in Wetness: Humedad extra, sumada a la de la lluvia y al atributo "wetness".
out Color: El color mojado.
out Roughness: La rugosidad mojada.
out Normal: La normal mojada.
out Coat: El peso del recubrimiento: la película de agua.
out Coat Roughness: La rugosidad de la película de agua.
out Coat Normal: La normal de la película, con las ondas de los charcos.
out Wetness: Cuánto está mojado el punto.
out Puddle: El charco en el punto.
> Solo de Tlender.
@example ShaderNodeTexNoise:Color > TlShaderNodeWetSurface:Color; TlShaderNodeWetSurface:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetSurface:Roughness > ShaderNodeBsdfPrincipled:Roughness; TlShaderNodeWetSurface:Coat > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexRainRipples
@tags lluvia ondas gotas charco anillos
Ondas de lluvia: anillos que nacen y se desvanecen en los charcos, animados por el tiempo de la escena.
in Normal: La normal de base (sin conexión, la de la superficie).
in Scale: El tamaño de los anillos.
in Intensity: Cuántas gotas caen (la densidad de los anillos).
in Strength: La fuerza del relieve.
out Height: La altura de las ondas.
out Normal: La normal con las ondas: conéctala a la Normal de un shader.
> Solo de Tlender.
@example TlShaderNodeTexRainRipples:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexRainDrops
@tags lluvia gotas vidrio ventana pared escurrir mojado rastro condensacion
Gotas de lluvia: gotas en una superficie, como en una ventana: gotitas que se quedan y gotas más grandes que bajan por caminos irregulares, deteniéndose y deslizándose, y dejan un rastro mojado con gotitas. Siempre bajan en el espacio del mundo (el -Z proyectado en la superficie): en una superficie plana ninguna escurre. Animadas por el tiempo de la escena.
in Normal: La normal de base (sin conexión, la de la superficie).
in Size: El tamaño de las celdas de las gotas, en metros (una gota que escurre tiene un radio de cerca del 40% de él).
in Density: Cuántas gotas pequeñas se quedan en la superficie.
in Running: Cuántas gotas más grandes escurren.
in Speed: La velocidad de las gotas que escurren (1: unos 5 cm/s con las paradas).
in Trail: Cuánta agua dejan atrás las gotas que escurren.
in Strength: La fuerza de la normal de las gotas.
in Time: Segundos sumados al tiempo de la escena (ventanas distintas con gotas en momentos distintos).
in Factor: Cuánto de la superficie tiene gotas (conecta Expuesto a la lluvia de Información de la lluvia).
out Height: La altura del agua de las gotas.
out Drops: Dónde hay gotas.
out Trail: El rastro mojado de las gotas que escurrieron.
out Wetness: El agua en la superficie: gotas y rastros.
out Normal: La normal a través de las gotas: conéctala a la Normal de un BSDF Vidrio (la refracción de las gotas) o a la Normal del recubrimiento de un BSDF Principled (paredes).
> Solo de Tlender. Con la lluvia encendida y Mojar todos los materiales, las paredes y ventanas que alcanza la lluvia ya tienen estas gotas (Mundo > Lluvia > Gotas en paredes y ventanas).
@example TlShaderNodeTexRainDrops:Normal > ShaderNodeBsdfGlass:Normal; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetShader
@tags mojado lluvia agua humedo empapado pelicula gotas charco oscuro brillo
Shader mojado: ponlo al final de la cadena de shaders: entra el Shader y sale el mismo shader mojado. Las partes difusas se oscurecen (el agua llena los poros), las brillantes se alisan, una película de agua queda encima y, en paredes y vidrios, gotas. Solo cambian los lóbulos del Shader que entra: los demás nodos del material quedan como están. Con Por la lluvia, el mojado es el de la lluvia en el punto (lo que alcanza, los charcos, el mojado propio y las gotas simuladas de los objetos que se mueven) por el Factor; sin la lluvia en la escena (o en la Vista previa del material), el Factor es el mojado. Funciona en Render X, Ray Tracing, Tiempo real y el viewport renderizado.
in Shader: El shader seco (un BSDF Principled, una mezcla...).
in Factor: Cuánto mojar (con la lluvia: multiplica su mojado; sin ella: es el mojado).
in Porosity: Cuánto se oscurece el difuso mojado (0,5: el de la lluvia; tela y tierra más, plástico menos).
in Wet Roughness: La rugosidad de las partes brillantes empapadas.
in Water Film: La fuerza de la película de agua encima (el reflejo del agua).
in Drops: Gotas en paredes y vidrios (y, en los objetos que se mueven, las gotas simuladas).
in Drop Size: El tamaño de las gotas, en metros.
out Shader: El shader mojado: conéctalo a la Superficie de la Salida del material.
out Mask: Dónde está mojado (0 a 1): para mezclar otras cosas por el mojado.
prop Pela chuva: Encendido: el mojado de la lluvia por el Factor; apagado: el Factor.
> Solo de Tlender: no va al .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeWetShader:Shader; TlShaderNodeWetShader:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSnowShader
@tags nieve nevar invierno blanco acumulacion cobertura hielo
Shader con nieve: ponlo al final de la cadena de shaders: entra el Shader y sale con la nieve encima donde se junta (un difuso blanco y áspero con el brillo de los cristales). Solo cambian los lóbulos del Shader que entra. Con Por la nieve y la nieve encendida (Mundo > Lluvia > Tipo: Nieve), la cobertura es la de la nieve en el punto (las superficies que alcanza, mirando hacia arriba, creciendo con el tiempo; en los objetos que se mueven, la nieve juntada en ellos) por el Factor; sin ella, el Factor cubre las superficies que miran hacia arriba hasta el Ángulo.
in Shader: El shader de abajo.
in Factor: Cuánta nieve (con la nieve: multiplica la cobertura; sin ella: la cobertura).
in Color: El color de la nieve.
in Angle: Las superficies más inclinadas que esto no guardan nieve (sin la nieve de la escena).
out Shader: El shader con la nieve: conéctalo a la Superficie de la Salida del material.
out Mask: Dónde hay nieve (0 a 1).
prop Pela neve: Encendido: la cobertura de la nieve de la escena por el Factor; apagado: el Factor por el Ángulo.
> Solo de Tlender: no va al .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeSnowShader:Shader; TlShaderNodeSnowShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeOutputWorld
@tags salida del mundo world fondo cielo
El final del árbol del Mundo: el fondo de la escena y la luz que viene de él.
in Surface: El shader del fondo (un Fondo).
in Volume: Un volumen que llena toda la escena (niebla).
@example ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node ShaderNodeBackground
@tags fondo mundo cielo luz ambiente
La luz del fondo del Mundo: el color (o un HDRI) que se ve al fondo y que ilumina la escena.
in Color: El color del cielo (conecta una Textura de entorno para un HDRI).
in Strength: La intensidad de la luz del cielo.
out Background: El shader de fondo: conéctalo a la Superficie de la Salida del mundo.
@example ShaderNodeTexGradient:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

# ---------------------------------------------------------------- Compositor

@node CompositorNodeRLayers
@tags capas de render pases imagen profundidad normal render
La imagen renderizada (F12) y sus pases: el comienzo del árbol de composición.
out Image: La imagen del render.
out Alpha: El alfa del render.
out Depth: La profundidad (distancia a la cámara), para el Desenfoque de lente y Combinar por profundidad.
out Normal: La normal del primer impacto.
out DiffCol: El color difuso (albedo) sin iluminación.
out Noisy Image: La imagen antes del eliminador de ruido.
out Vector: Los vectores de movimiento (Salida > Pases > Vector), para el Desenfoque vectorial.
out Denoising Normal: La normal guía del eliminador de ruido.
out Denoising Albedo: El albedo guía del eliminador de ruido.
out AO: La oclusión ambiental (Capas de render > AO).
out Shadow Catcher: La sombra que los objetos hacen sobre los shadow catchers (1 = sin sombra), para oscurecer el video de fondo.
out TlObjectMatte: La máscara de los objetos renderizados (sin los shadow catchers ni los holdouts).
out TlCatcherMatte: La máscara de los shadow catchers: dónde cubren la imagen.
out TlVolume: El pase de Volumen: lo que el humo, el fuego y la niebla emiten y dispersan, vistos desde la cámara (active Salida > Pase de volumen). La imagen menos él es el resto de la escena.
@example CompositorNodeRLayers:Image > NodeGroupOutput:Image

@node CompositorNodeImage
@tags imagen archivo foto fondo
Una imagen de archivo (o de la escena) para la composición: fondos, texturas, logotipos.
out Image: La imagen.
out Alpha: El alfa de la imagen.
@example CompositorNodeImage:Image > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeRGB
@tags color constante
Un color constante (en toda la imagen).
out Color: El color elegido.
@example CompositorNodeRGB:Color > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeBokehImage
@tags imagen de bokeh laminas apertura
Genera la forma del bokeh (la apertura de la lente) para el Desenfoque bokeh.
in Flaps: El número de láminas de la apertura.
in Angle: La rotación de la forma.
in Roundness: El redondeo de las láminas (1 = círculo).
in Catadioptric Size: El agujero en el medio (lentes catadióptricas: bokeh en anillo).
in Color Shift: La aberración cromática en el borde.
out Image: La forma del bokeh.
@example CompositorNodeBokehImage:Image > CompositorNodeBokehBlur:Bokeh; CompositorNodeRLayers:Image > CompositorNodeBokehBlur:Image; CompositorNodeBokehBlur:Image > NodeGroupOutput:Image

@node NodeGroupOutput
@tags salida del grupo composicion resultado final
El resultado de la composición (Blender 5.x): la imagen que muestra el F12 y graba el Ctrl+F12.
in Image: La imagen final.
@example CompositorNodeRLayers:Image > NodeGroupOutput:Image

@node CompositorNodeViewer
@tags visor viewer vista previa fondo
Muestra una imagen en el fondo del Compositor y en el Editor de imágenes, sin cambiar el resultado. Ctrl+Mayús+clic en un nodo conecta su salida aquí.
in Image: La imagen a ver.
@example CompositorNodeRLayers:Depth > CompositorNodeNormalize:Value; CompositorNodeNormalize:Value > CompositorNodeViewer:Image

@node CompositorNodeOutputFile
@tags salida de archivo grabar exr png fotogramas
Graba la imagen que llega en un archivo en cada render (la ruta está en el nodo; #### es el fotograma), en el formato de la pestaña Salida.
in Image: La imagen grabada.
@example CompositorNodeRLayers:Image > CompositorNodeOutputFile:Image

@node CompositorNodeAlphaOver
@tags superposicion alfa over juntar capas
Pone una imagen encima de otra por el alfa de la de arriba.
in Background: La imagen de abajo.
in Foreground: La imagen de arriba (con alfa).
in Straight Alpha: La imagen de arriba tiene alfa directo (no premultiplicado).
@example CompositorNodeImage:Image > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeCurveRGB
@tags curvas rgb color contraste
Curvas de color por canal en la imagen, con niveles de negro y blanco.
prop Extensão: Fuera de los puntos: Extender horizontal o Extender extrapolado.
in Black Level: El color que se vuelve negro.
in White Level: El color que se vuelve blanco.
@example CompositorNodeRLayers:Image > CompositorNodeCurveRGB:Image; CompositorNodeCurveRGB:Image > NodeGroupOutput:Image

@node CompositorNodeColorBalance
@tags balance de color lift gamma gain cdl correccion de color punto blanco
Corrección de color: Lift/Gamma/Gain (sombras, medios tonos, luces), Offset/Power/Slope (ASC-CDL) o punto blanco (temperatura y tinte).
in Base Lift: Aclara u oscurece las sombras.
in Color Lift: El color de las sombras.
in Base Gamma: Los medios tonos.
in Color Gamma: El color de los medios tonos.
in Base Gain: Las luces.
in Color Gain: El color de las luces.
in Base Offset: Suma a toda la imagen.
in Color Offset: El color sumado.
in Base Power: El exponente.
in Color Power: El exponente por canal.
in Base Slope: Multiplica la imagen.
in Color Slope: La multiplicación por canal.
in Input Temperature: La temperatura de color de la luz de la escena.
in Input Tint: La desviación verde-magenta de la luz de la escena.
in Output Temperature: La temperatura que debe tener la imagen.
in Output Tint: La desviación verde-magenta que debe tener la imagen.
@example CompositorNodeRLayers:Image > CompositorNodeColorBalance:Image; CompositorNodeColorBalance:Image > NodeGroupOutput:Image

@node CompositorNodeHueSat
@tags matiz saturacion valor hsv
Ajusta el matiz, la saturación y el valor de la imagen.
in Hue: Gira el matiz (0,5 no cambia).
in Saturation: Multiplica la saturación.
in Value: Multiplica el brillo.
@example CompositorNodeRLayers:Image > CompositorNodeHueSat:Image; CompositorNodeHueSat:Image > NodeGroupOutput:Image

@node CompositorNodeBrightContrast
@tags brillo contraste
Ajusta el brillo y el contraste de la imagen.
in Brightness: Suma al brillo.
in Contrast: Aumenta o reduce el contraste.
@example CompositorNodeRLayers:Image > CompositorNodeBrightContrast:Image; CompositorNodeBrightContrast:Image > NodeGroupOutput:Image

@node CompositorNodeExposure
@tags exposicion pasos ev
Cambia la exposición en pasos: +1 duplica la luz, −1 la reduce a la mitad.
in Exposure: Los pasos de exposición.
@example CompositorNodeRLayers:Image > CompositorNodeExposure:Image; CompositorNodeExposure:Image > NodeGroupOutput:Image

@node CompositorNodeInvert
@tags invertir negativo alfa
Invierte el color y/o el alfa de la imagen.
in Color: La imagen a invertir.
in Invert Color: Invierte los colores.
in Invert Alpha: Invierte el alfa.
out Color: La imagen invertida.
@example CompositorNodeRLayers:Image > CompositorNodeInvert:Color; CompositorNodeInvert:Color > NodeGroupOutput:Image

@node CompositorNodeRGBToBW
@tags blanco y negro gris luminancia
Convierte la imagen en gris por la luminancia.
out Val: La imagen en gris.
@example CompositorNodeRLayers:Image > CompositorNodeRGBToBW:Image; CompositorNodeRGBToBW:Val > NodeGroupOutput:Image

@node CompositorNodePosterize
@tags posterizar niveles franjas
Reduce el número de tonos por canal (efecto póster).
in Steps: Cuántos tonos por canal.
@example CompositorNodeRLayers:Image > CompositorNodePosterize:Image; CompositorNodePosterize:Image > NodeGroupOutput:Image

@node CompositorNodeSetAlpha
@tags definir alfa mascara recorte
Cambia el alfa de la imagen por una máscara.
in Alpha: El nuevo alfa (una máscara).
in Type: Aplicar máscara (multiplica el alfa) o Reemplazar alfa.
@example CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeEllipseMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeTonemap
@tags mapeo de tonos hdr tonemap fotorreceptor
Comprime una imagen HDR (con valores por encima de 1) para la pantalla: Simple (Reinhard) o Fotorreceptor.
in Key: El gris medio deseado (Simple).
in Balance: Equilibra luces y sombras (Simple).
in Gamma: La gamma de salida (Simple).
in Intensity: El brillo (Fotorreceptor).
in Contrast: El contraste (Fotorreceptor).
in Light Adaptation: Adapta cada píxel a la luz local.
in Chromatic Adaptation: Corrige el color de la luz.
@example CompositorNodeRLayers:Image > CompositorNodeTonemap:Image; CompositorNodeTonemap:Image > NodeGroupOutput:Image

@node CompositorNodeBlur
@tags desenfoque blur gaussiano
Desenfoca la imagen (gaussiano, caja, tienda...), con tamaño en píxeles en X e Y.
in Size: El radio del desenfoque en píxeles, en X y en Y.
in Extend Bounds: Agranda la imagen para que el desenfoque pase del borde.
in Separable: Desenfoca en X y luego en Y (más rápido; el mismo resultado en los tipos separables).
@example CompositorNodeRLayers:Image > CompositorNodeBlur:Image; CompositorNodeBlur:Image > NodeGroupOutput:Image

@node CompositorNodeBokehBlur
@tags desenfoque bokeh lente
Desenfoca con una forma de bokeh (de una Imagen de bokeh).
in Bokeh: La forma del bokeh.
in Size: El tamaño del desenfoque.
in Mask: Dónde desenfocar.
in Extend Bounds: Agranda la imagen para que el desenfoque pase del borde.
@example CompositorNodeBokehImage:Image > CompositorNodeBokehBlur:Bokeh; CompositorNodeRLayers:Image > CompositorNodeBokehBlur:Image; CompositorNodeBokehBlur:Image > NodeGroupOutput:Image

@node CompositorNodeDefocus
@tags desenfoque de lente dof profundidad de campo foco
Profundidad de campo en la composición: desenfoca por la profundidad, con la forma de las láminas y el número f.
in Z: La profundidad (el pase Depth) o un radio de desenfoque directo.
in bokeh: La forma del bokeh (número de láminas o círculo).
in angle: La rotación de las láminas.
in f_stop: La apertura: menor desenfoca más (128 casi no desenfoca).
in blur_max: El radio máximo en píxeles.
in use_zbuffer: Usa la profundidad de la cámara (con el foco de la cámara); apagado, Z es el radio.
in z_scale: Multiplica Z cuando es el radio.
@example CompositorNodeRLayers:Image > CompositorNodeDefocus:Image; CompositorNodeRLayers:Depth > CompositorNodeDefocus:Z; CompositorNodeDefocus:Image > NodeGroupOutput:Image

@node CompositorNodeGlare
@tags resplandor glare bloom destellos fantasmas estrella rayos de sol
Resplandores de las partes claras: Bloom, Destellos (estrella de lente), Fantasmas, Brillo de niebla, Estrella simple y Rayos de sol.
in Type: El tipo de resplandor.
in Quality: Alta, Media o Baja (la resolución del cálculo).
in Highlights Threshold: El brillo a partir del cual un píxel resplandece.
in Highlights Smoothness: Suaviza el paso por el umbral.
in Clamp Highlights: Limita el brillo de las luces.
in Maximum Highlights: El brillo máximo de las luces.
in Strength: La fuerza del resplandor sumado.
in Saturation: La saturación del resplandor.
in Tint: El color del resplandor.
in Size: El tamaño del Bloom y del Brillo de niebla.
in Streaks: Cuántos destellos.
in Streaks Angle: La rotación de los destellos.
in Iterations: Las pasadas (destellos y fantasmas más largos).
in Fade: Cuánto se desvanecen los destellos a lo largo.
in Color Modulation: La aberración de color en destellos y fantasmas.
in Diagonal Star: La estrella simple en las diagonales.
in Jitter: Variación en los rayos de sol.
out Glare: Solo el resplandor.
out Highlights: Solo las luces que resplandecen.
@example CompositorNodeRLayers:Image > CompositorNodeGlare:Image; CompositorNodeGlare:Image > NodeGroupOutput:Image

@node CompositorNodeDenoise
@tags eliminar ruido denoise oidn
Elimina el ruido con Open Image Denoise, guiado por el albedo y la normal.
in Albedo: El albedo guía (el pase Denoising Albedo).
in Normal: La normal guía (el pase Denoising Normal).
in HDR: La imagen tiene valores por encima de 1.
in Prefilter: Ninguno, Rápido o Preciso: filtra las guías antes.
in Quality: La calidad del OIDN (Seguir la escena, Alta, Equilibrada, Rápida).
@example CompositorNodeRLayers:Noisy Image > CompositorNodeDenoise:Image; CompositorNodeRLayers:Denoising Albedo > CompositorNodeDenoise:Albedo; CompositorNodeRLayers:Denoising Normal > CompositorNodeDenoise:Normal; CompositorNodeDenoise:Image > NodeGroupOutput:Image

@node CompositorNodeFilter
@tags filtro nitidez suavizar laplace sobel bordes
Filtros de convolución 3x3: suavizar, nitidez, detectar bordes (Laplace, Sobel, Prewitt, Kirsch) y sombra.
@example CompositorNodeRLayers:Image > CompositorNodeFilter:Image; CompositorNodeFilter:Image > NodeGroupOutput:Image

@node CompositorNodeDilateErode
@tags dilatar erosionar mascara expandir encoger difuminado
Agranda (positivo) o encoge (negativo) una máscara, por pasos, por umbral, por distancia o con difuminado.
in Mask: La máscara.
in Size: Cuánto agranda (positivo) o encoge (negativo), en píxeles.
in Falloff Size: El ancho de la transición (Umbral).
in Falloff: La curva del difuminado.
out Mask: La máscara dilatada o erosionada.
@example CompositorNodeRLayers:Alpha > CompositorNodeDilateErode:Mask; CompositorNodeDilateErode:Mask > NodeGroupOutput:Image

@node CompositorNodeKuwahara
@tags kuwahara pintura al oleo filtro artistico
Filtro de Kuwahara: da a la imagen aspecto de pintura al óleo (clásico o anisotrópico, que sigue los bordes).
in Size: El tamaño de las pinceladas.
in Uniformity: Cuánto se alinean las pinceladas (anisotrópico).
in Sharpness: La nitidez de los bordes (anisotrópico).
in Eccentricity: El alargamiento de las pinceladas (anisotrópico).
in High Precision: Cálculo más preciso en el clásico (imágenes grandes).
@example CompositorNodeRLayers:Image > CompositorNodeKuwahara:Image; CompositorNodeKuwahara:Image > NodeGroupOutput:Image

@node CompositorNodePixelate
@tags pixelar pixel art bloques
Pixela la imagen en bloques.
in Color: La imagen.
in Size: El tamaño de los bloques en píxeles.
out Color: La imagen pixelada.
@example CompositorNodeRLayers:Image > CompositorNodePixelate:Color; CompositorNodePixelate:Color > NodeGroupOutput:Image

@node CompositorNodeVecBlur
@tags desenfoque vectorial motion blur movimiento
Desenfoque de movimiento por los vectores de movimiento del render (más barato que el desenfoque de movimiento del render).
in Speed: Los vectores de movimiento (pase Vector).
in Depth: La profundidad, para ordenar lo que está delante.
in Samples: Cuántas muestras a lo largo del movimiento.
in Shutter: El tiempo del obturador (fotogramas).
@example CompositorNodeRLayers:Image > CompositorNodeVecBlur:Image; CompositorNodeRLayers:Vector > CompositorNodeVecBlur:Speed; CompositorNodeRLayers:Depth > CompositorNodeVecBlur:Depth; CompositorNodeVecBlur:Image > NodeGroupOutput:Image

@node CompositorNodeKeying
@tags keying chroma key pantalla verde recorte
Recorta un fondo de color (pantalla verde o azul) con pre y posprocesado y eliminación del reflejo verde.
in Key Color: El color del fondo a recortar.
in Preprocess Blur Size: Desenfoca la imagen antes (quita el ruido del fondo).
in Key Balance: El equilibrio entre los otros canales en el cálculo.
in Black Level: Por debajo de esto, la máscara se vuelve 0.
in White Level: Por encima de esto, la máscara se vuelve 1.
in Edge Search Size: Dónde buscar los bordes.
in Edge Tolerance: La tolerancia de los bordes.
in Garbage Matte: Zonas siempre recortadas.
in Core Matte: Zonas siempre mantenidas.
in Postprocess Blur Size: Desenfoca la máscara.
in Postprocess Dilate Size: Agranda o encoge la máscara.
in Postprocess Feather Size: El difuminado de la máscara.
in Feather Falloff: La curva del difuminado.
in Despill Strength: Cuánto del reflejo del color del fondo se quita.
in Despill Balance: El equilibrio de la eliminación.
out Matte: La máscara (1 en lo que queda).
out Edges: Los bordes encontrados.
@example CompositorNodeImage:Image > CompositorNodeKeying:Image; CompositorNodeKeying:Image > NodeGroupOutput:Image

@node CompositorNodeChromaMatte
@tags chroma key recorte color
Recorta un color por el ángulo de matiz a su alrededor.
in Key Color: El color a recortar.
in Minimum: El ángulo totalmente recortado.
in Maximum: El ángulo donde termina el recorte.
in Falloff: La suavidad del recorte.
out Matte: La máscara.
@example CompositorNodeImage:Image > CompositorNodeChromaMatte:Image; CompositorNodeChromaMatte:Image > NodeGroupOutput:Image

@node CompositorNodeEllipseMask
@tags mascara eliptica circulo vineta
Dibuja una elipse en una máscara (sumando, restando, multiplicando o invirtiendo).
in Operation: Cómo se combina la elipse con la máscara de entrada.
in Mask: La máscara de entrada.
in Value: El valor de la elipse.
in Position: El centro (0 a 1).
in Size: El ancho y el alto (fracción de la imagen).
in Rotation: La rotación.
@example CompositorNodeEllipseMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeBoxMask
@tags mascara rectangular rectangulo
Dibuja un rectángulo en una máscara.
in Operation: Cómo se combina el rectángulo con la máscara de entrada.
in Mask: La máscara de entrada.
in Value: El valor del rectángulo.
in Position: El centro (0 a 1).
in Size: El ancho y el alto (fracción de la imagen).
in Rotation: La rotación.
@example CompositorNodeBoxMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeTransform
@tags transformar mover girar escalar
Mueve, gira y escala la imagen de una vez.
in X: El desplazamiento en X (píxeles).
in Y: El desplazamiento en Y (píxeles).
in Angle: La rotación.
in Scale: La escala.
@example CompositorNodeRLayers:Image > CompositorNodeTransform:Image; CompositorNodeTransform:Image > NodeGroupOutput:Image

@node CompositorNodeScale
@tags escala redimensionar tamano
Redimensiona la imagen: relativo, absoluto, al tamaño de la escena o del render.
in Type: Relativo (factor), Absoluto (píxeles), Tamaño de la escena o Tamaño del render.
in X: El factor o el ancho.
in Y: El factor o el alto.
in Frame Type: En el tamaño del render: Estirar, Ajustar o Recortar.
@example CompositorNodeImage:Image > CompositorNodeScale:Image; CompositorNodeScale:Image > NodeGroupOutput:Image

@node CompositorNodeTranslate
@tags mover desplazar
Mueve la imagen en píxeles.
in X: El desplazamiento en X.
in Y: El desplazamiento en Y.
@example CompositorNodeRLayers:Image > CompositorNodeTranslate:Image; CompositorNodeTranslate:Image > NodeGroupOutput:Image

@node CompositorNodeRotate
@tags girar rotacion
Gira la imagen alrededor del centro.
in Angle: El ángulo.
@example CompositorNodeRLayers:Image > CompositorNodeRotate:Image; CompositorNodeRotate:Image > NodeGroupOutput:Image

@node CompositorNodeCrop
@tags recortar cortar crop
Recorta un rectángulo de la imagen.
in X: El borde izquierdo (píxeles).
in Y: El borde inferior (píxeles).
in Width: El ancho.
in Height: El alto.
in Alpha Crop: Mantiene el tamaño y deja el resto transparente.
@example CompositorNodeRLayers:Image > CompositorNodeCrop:Image; CompositorNodeCrop:Image > NodeGroupOutput:Image

@node CompositorNodeFlip
@tags espejar voltear flip
Espeja la imagen en horizontal y/o en vertical.
in Flip X: Espeja en horizontal.
in Flip Y: Espeja en vertical.
@example CompositorNodeRLayers:Image > CompositorNodeFlip:Image; CompositorNodeFlip:Image > NodeGroupOutput:Image

@node CompositorNodeLensdist
@tags distorsion de lente barril cojin aberracion cromatica
Distorsión de lente (barril o cojín) y aberración cromática.
in Distortion: Positivo da barril, negativo cojín.
in Dispersion: La aberración cromática (canales separados en los bordes).
in Jitter: Suaviza la dispersión con muestras aleatorias.
in Fit: Escala para que la imagen cubra el cuadro.
@example CompositorNodeRLayers:Image > CompositorNodeLensdist:Image; CompositorNodeLensdist:Image > NodeGroupOutput:Image

@node CompositorNodeSeparateColor
@tags separar color canales rgb hsv ycbcr yuv
Separa la imagen en canales: RGB, HSV, HSL, YCbCr o YUV, y el alfa.
prop Modo: El espacio de los canales.
prop Modo YCbCr: La norma del YCbCr (ITU 601, ITU 709 o JPEG).
out Red: El 1.er canal.
out Green: El 2.º canal.
out Blue: El 3.er canal.
out Alpha: El alfa.
@example CompositorNodeRLayers:Image > CompositorNodeSeparateColor:Image; CompositorNodeSeparateColor:Red > NodeGroupOutput:Image

@node CompositorNodeCombineColor
@tags combinar color canales
Junta canales en una imagen (RGB, HSV, HSL, YCbCr o YUV) con alfa.
prop Modo: El espacio de los canales.
prop Modo YCbCr: La norma del YCbCr.
in Red: El 1.er canal.
in Green: El 2.º canal.
in Blue: El 3.er canal.
@example CompositorNodeRLayers:Alpha > CompositorNodeCombineColor:Red; CompositorNodeCombineColor:Image > NodeGroupOutput:Image

@node CompositorNodeZcombine
@tags combinar por profundidad z depth juntar renders
Junta dos imágenes por lo que está más cerca de la cámara en cada píxel.
in A: La primera imagen.
in Depth A: La profundidad de la primera.
in B: La segunda imagen.
in Depth B: La profundidad de la segunda.
in Use Alpha: Mezcla por el alfa de la imagen de delante.
in Anti-Alias: Suaviza el borde entre las dos.
out Result: La imagen combinada.
out Depth: La profundidad combinada.
@example CompositorNodeRLayers:Image > CompositorNodeZcombine:A; CompositorNodeRLayers:Depth > CompositorNodeZcombine:Depth A; CompositorNodeZcombine:Result > NodeGroupOutput:Image

@node CompositorNodeSwitch
@tags alternar switch elegir
Elige una de dos imágenes por una casilla.
in Switch: Encendido elige la imagen Encendido.
in Off: La imagen cuando está apagado.
in On: La imagen cuando está encendido.
@example CompositorNodeRLayers:Image > CompositorNodeSwitch:On; CompositorNodeSwitch:Image > NodeGroupOutput:Image

@node CompositorNodeSplit
@tags dividir antes despues comparar
Muestra dos imágenes divididas por una línea (comparar antes y después).
in Position: El punto de la línea (0 a 1).
in Rotation: El ángulo de la línea.
in Image: La primera imagen.
in Image_001: La segunda imagen.
@example CompositorNodeRLayers:Image > CompositorNodeSplit:Image; CompositorNodeRLayers:Noisy Image > CompositorNodeSplit:Image_001; CompositorNodeSplit:Image > NodeGroupOutput:Image

@node CompositorNodeMovieClip
@tags clip pelicula video tracking fondo
El fotograma de un clip de película (Editor de clips) en el fotograma actual de la escena, con su estabilización 2D.
out Image: El fotograma del clip.
out Alpha: El alfa del clip.
out Offset X: El desplazamiento horizontal de la estabilización 2D en este fotograma.
out Offset Y: El desplazamiento vertical de la estabilización 2D en este fotograma.
out Scale: La escala de la estabilización 2D en este fotograma.
out Angle: La rotación de la estabilización 2D en este fotograma.
@example CompositorNodeMovieClip:Image > NodeGroupOutput:Image

@node CompositorNodeMovieDistortion
@tags lente distorsion tracking clip
Quita o pone la distorsión de lente del clip (por la cámara resuelta en el tracking): quítala para trabajar y vuelve a ponerla antes de mezclar con el video.
in Image: La imagen.
in Type: Quitar distorsión o Distorsionar.
out Image: La imagen con la distorsión quitada o puesta.
@example CompositorNodeRLayers:Image > CompositorNodeMovieDistortion:Image; CompositorNodeMovieDistortion:Image > NodeGroupOutput:Image

@node CompositorNodeStabilize
@tags estabilizar temblor tracking clip
Estabiliza la imagen con la estabilización 2D del clip (los trackers de estabilización del Editor de clips).
in Image: La imagen.
in Interpolation: Cómo se leen los píxeles después de mover: Más cercano, Bilineal o Bicúbica.
in Invert: Hace lo inverso: vuelve a poner el temblor (para juntar un render estabilizado con el video original).
out Image: La imagen estabilizada.
@example CompositorNodeMovieClip:Image > CompositorNodeStabilize:Image; CompositorNodeStabilize:Image > NodeGroupOutput:Image

@node TlCompositorNodeTrackComposite
@tags tracking mezclar video sombra grano composicion
Mezclar con el clip (solo de Tlender): pone el render sobre el video con tracking con la distorsión de lente, el desenfoque, el grano y el color del video, y oscurece el video con la sombra de los objetos. El Todo automático del tracking arma el árbol con él.
in Image: El render (Capas de render > Imagen).
in Matte: La máscara de los objetos (sin conexión, el alfa del render).
in Shadow: La sombra en los shadow catchers (1 = sin sombra).
in Plate: El video de fondo (Clip de película).
in Shadow Strength: Cuánto oscurece la sombra el video.
in Grain: El grano medido en el video, puesto en el render (0: sin grano).
in Blur: El desenfoque medido en el video, aplicado al render.
in Color Match: Cuánto se iguala el color del render al del video.
in Distort: Aplica al render la distorsión de lente del clip.
out Image: El render mezclado con el video.
> Solo de Tlender.
@example CompositorNodeRLayers:Image > TlCompositorNodeTrackComposite:Image; CompositorNodeMovieClip:Image > TlCompositorNodeTrackComposite:Plate; TlCompositorNodeTrackComposite:Image > NodeGroupOutput:Image

@node CompositorNodeMask
@tags mascara rotoscopia roto recorte
La máscara de rotoscopia (editor Rotoscopia) en el fotograma actual, como una imagen en gris.
in Size Source: Escena (el tamaño del render) o Fijo (el Ancho y el Alto).
in Size X: El ancho en píxeles con el tamaño Fijo.
in Size Y: El alto en píxeles con el tamaño Fijo.
in Feather: Usa la pluma de las formas.
in Motion Blur: Desenfoca las formas que se mueven durante el obturador.
in Motion Blur Samples: Cuántas muestras en el tiempo.
in Motion Blur Shutter: La apertura del obturador, en fotogramas.
out Mask: La máscara (0 a 1).
@example CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeCryptomatteV2
@tags cryptomatte matte id objeto material asset mascara recorte seleccionar cuentagotas
El matte de objetos, materiales o assets elegidos por nombre, sacado de los pases de ID del render (Cryptomatte), con los bordes suavizados.
in Image: La imagen que sale recortada por el matte.
in Layer: De dónde vienen los nombres: Objeto, Material o Asset (el objeto padre de todos).
out Image: La imagen multiplicada por el matte (con alfa).
out Matte: El matte (0 a 1).
out Pick: Un color por objeto, para ver qué toma el cuentagotas.
- Los nombres quedan en la lista del nodo: márquelos en la lista, escríbalos separados por comas, o use el cuentagotas y haga clic en el objeto en el fondo del Compositor (Ctrl + clic lo quita).
- Necesita un render (F12); los mismos pases van al EXR multicapa con Salida > Cryptomatte activado.
@example CompositorNodeRLayers:Image > CompositorNodeCryptomatteV2:Image; CompositorNodeCryptomatteV2:Image > NodeGroupOutput:Image

@node CompositorNodeNormalize
@tags normalizar profundidad intervalo
Lleva los valores de la imagen a 0 a 1 (del menor al mayor): ver la profundidad.
in Value: Los valores (un pase como la profundidad).
out Value: Los valores de 0 a 1.
@example CompositorNodeRLayers:Depth > CompositorNodeNormalize:Value; CompositorNodeNormalize:Value > CompositorNodeViewer:Image

# ---------------------------------------------------------------- AnimGraph

@node AnimGraph.Output
@tags pose de salida resultado animgraph
El final del grafo: la pose que llega aquí es la de la armature en cada fotograma (antes de las restricciones).
in Pose: La pose final.
@example AnimGraph.Clip:Pose > AnimGraph.Output:Pose

@node AnimGraph.Clip
@tags reproducir clip action animacion bucle
Reproduce una action con su propio reloj: velocidad, bucle, inicio, espejar y "en el sitio" (quita el movimiento horizontal de la raíz) están en el nodo.
in Multiplicador: Multiplica la velocidad (conecta un parámetro para acelerar y frenar).
@example AnimGraph.Clip:Pose > AnimGraph.Output:Pose

@node AnimGraph.ClipAtTime
@tags clip en el tiempo pose fija scrub
La pose de una action en un tiempo elegido (en fotogramas, o de 0 a 1 del intervalo con "normalizado"): apuntar, poses dirigidas por parámetros.
in Tempo: El tiempo leído de la action.
@example AnimGraph.Parameter:Value > AnimGraph.ClipAtTime:Tempo; AnimGraph.ClipAtTime:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendSpace1D
@tags blend space 1d locomocion andar correr velocidad
Clips colocados en una línea (quieto, andar, correr) y mezclados por la posición X, con las fases sincronizadas para que los pasos no resbalen.
in X: La posición en la línea (por ejemplo la velocidad).
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendSpace2D
@tags blend space 2d direccion velocidad lateral
Clips colocados en un plano y mezclados por la posición (X, Y): dirección y velocidad de la locomoción.
in X: La posición horizontal (por ejemplo la dirección).
in Y: La posición vertical (por ejemplo la velocidad).
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace2D:X; AnimGraph.Parameter#2:Value > AnimGraph.BlendSpace2D:Y; AnimGraph.BlendSpace2D:Pose > AnimGraph.Output:Pose

@node AnimGraph.RandomClip
@tags clip aleatorio idle variacion
Elige un clip de la lista al azar (por el peso de cada uno) cada vez que termina el actual: variaciones de reposo.
@example AnimGraph.RandomClip:Pose > AnimGraph.Output:Pose

@node AnimGraph.Keyed
@tags animacion con keyframes capas keys
La animación con keyframes del propio objeto (las capas), como pose del grafo.
@example AnimGraph.Keyed:Pose > AnimGraph.Output:Pose

@node AnimGraph.RestPose
@tags pose de reposo rest
La pose de reposo de la armature.
@example AnimGraph.RestPose:Pose > AnimGraph.Output:Pose

@node AnimGraph.Blend
@tags mezclar poses blend alfa
Mezcla dos poses por el alfa (rotaciones por cuaternión).
in A: La pose cuando el alfa es 0.
in B: La pose cuando el alfa es 1.
in Alfa: Cuánto de B.
@example AnimGraph.Clip:Pose > AnimGraph.Blend:A; AnimGraph.Clip#2:Pose > AnimGraph.Blend:B; AnimGraph.Parameter:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendByBool
@tags mezclar por booleano condicion
Cambia entre dos poses por un booleano, con una transición suave (el tiempo de mezcla está en el nodo).
in Ativo: El booleano (un parámetro): distinto de 0 elige Verdadero.
in Verdadeiro: La pose cuando está activo.
in Falso: La pose cuando no.
@example AnimGraph.Parameter:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.Clip:Pose > AnimGraph.BlendByBool:Verdadeiro; AnimGraph.RestPose:Pose > AnimGraph.BlendByBool:Falso; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendByInt
@tags mezclar por indice elegir pose
Elige una de varias poses por el índice, con transición suave. Añade o quita entradas en el nodo.
in Índice: Qué pose (0 es la primera entrada de pose).
@example AnimGraph.Parameter:Value > AnimGraph.BlendByInt:Índice; AnimGraph.BlendByInt:Pose > AnimGraph.Output:Pose

@node AnimGraph.LayeredBlend
@tags mezcla por huesos capa parte superior torso
Pone una pose encima de otra solo en una rama de huesos (a partir del hueso elegido en el nodo): saludar andando, disparar corriendo.
in Base: La pose de todo el cuerpo.
in Camada: La pose aplicada en la rama.
in Peso: Cuánto de la capa.
@example AnimGraph.Clip:Pose > AnimGraph.LayeredBlend:Base; AnimGraph.Clip#2:Pose > AnimGraph.LayeredBlend:Camada; AnimGraph.LayeredBlend:Pose > AnimGraph.Output:Pose

@node AnimGraph.ApplyAdditive
@tags aplicar aditivo respirar retroceso
Suma una pose aditiva (la diferencia de una pose a una referencia) encima de la base: respiración, retroceso de disparo.
in Base: La pose de base.
in Aditivo: La pose aditiva (de un Crear aditivo).
in Alfa: Cuánto del aditivo.
@example AnimGraph.Clip:Pose > AnimGraph.ApplyAdditive:Base; AnimGraph.MakeAdditive:Pose > AnimGraph.ApplyAdditive:Aditivo; AnimGraph.ApplyAdditive:Pose > AnimGraph.Output:Pose

@node AnimGraph.MakeAdditive
@tags crear aditivo diferencia referencia
Crea una pose aditiva: la pose menos la referencia (lo que cambia), para el Aplicar aditivo.
in Pose: La pose.
in Referência: La pose de referencia (en general la de reposo o el primer fotograma).
@example AnimGraph.Clip:Pose > AnimGraph.MakeAdditive:Pose; AnimGraph.RestPose:Pose > AnimGraph.MakeAdditive:Referência; AnimGraph.MakeAdditive:Pose > AnimGraph.ApplyAdditive:Aditivo; AnimGraph.ApplyAdditive:Pose > AnimGraph.Output:Pose

@node AnimGraph.StateMachine
@tags maquina de estados transiciones estados condiciones
Estados (una entrada de pose cada uno) y transiciones con condiciones sobre los parámetros, por fundido o inercialización. Haz clic en Abrir para editarla.
- Un estado "Cualquier estado" lleva a un estado desde cualquier lugar (morir, saltar).
@example AnimGraph.StateMachine:Pose > AnimGraph.Output:Pose

@node AnimGraph.Mirror
@tags espejar pose izquierda derecha
Intercambia los lados izquierdo y derecho de la pose (.L y .R), con la cuenta exacta para huesos sin reposo simétrico.
@example AnimGraph.Clip:Pose > AnimGraph.Mirror:Pose; AnimGraph.Mirror:Pose > AnimGraph.Output:Pose

@node AnimGraph.Speed
@tags velocidad del tiempo ritmo camara lenta
Cambia la velocidad del tiempo de todo lo que viene antes (cámara lenta).
in Taxa: La velocidad: 1 normal, 0,5 la mitad.
@example AnimGraph.Clip:Pose > AnimGraph.Speed:Pose; AnimGraph.Speed:Pose > AnimGraph.Output:Pose

@node AnimGraph.TwoBoneIK
@tags ik dos huesos brazo pierna alcanzar objetivo
Dobla un miembro de dos huesos (brazo, pierna) para que la punta alcance un objetivo: un hueso o el punto X/Y/Z. El polo (un hueso) orienta el codo.
in X: La X del objetivo (cuando no hay hueso objetivo), en el espacio de la armature.
in Y: La Y del objetivo.
in Z: La Z del objetivo.
@example AnimGraph.Clip:Pose > AnimGraph.TwoBoneIK:Pose; AnimGraph.TwoBoneIK:Pose > AnimGraph.Output:Pose

@node AnimGraph.LookAt
@tags mirar a apuntar cabeza ojos
Apunta un eje de un hueso (cabeza, ojos) a un objetivo, con un límite de ángulo opcional.
in X: La X del objetivo (cuando no hay hueso objetivo).
in Y: La Y del objetivo.
in Z: La Z del objetivo.
@example AnimGraph.Clip:Pose > AnimGraph.LookAt:Pose; AnimGraph.LookAt:Pose > AnimGraph.Output:Pose

@node AnimGraph.TransformBone
@tags transformar hueso rotacion ubicacion desplazar
Suma (o reemplaza) rotación y ubicación en un hueso: ajustes procedurales dirigidos por parámetros.
in Rotação X: La rotación en X (grados).
in Rotação Y: La rotación en Y (grados).
in Rotação Z: La rotación en Z (grados).
in Local X: La ubicación en X.
in Local Y: La ubicación en Y.
in Local Z: La ubicación en Z.
@example AnimGraph.Oscillator:Value > AnimGraph.TransformBone:Rotação Z; AnimGraph.RestPose:Pose > AnimGraph.TransformBone:Pose; AnimGraph.TransformBone:Pose > AnimGraph.Output:Pose

@node AnimGraph.Spring
@tags muelle jiggle balanceo cola oreja pelo
Una cadena de huesos que se retrasa y se balancea como un muelle (cola, orejas, coleta): rigidez, amortiguación y gravedad en el nodo.
@example AnimGraph.Clip:Pose > AnimGraph.Spring:Pose; AnimGraph.Spring:Pose > AnimGraph.Output:Pose

@node AnimGraph.Parameter
@tags parametro variable control
El valor de un parámetro del grafo (número, entero, booleano o disparador), que tiene keys en la línea de tiempo o cambia en la vista previa en vivo.
out Value: El valor del parámetro.
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.Value
@tags valor constante numero
Un número constante.
out Value: El número.
@example AnimGraph.Value:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.Math
@tags matematicas sumar multiplicar seno
Una operación con dos números (sumar, multiplicar, mínimo, potencia, seno, limitar 0-1...).
in A: El primer número.
in B: El segundo número.
out Value: El resultado.
@example AnimGraph.Parameter:Value > AnimGraph.Math:A; AnimGraph.Math:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.MapRange
@tags mapear rango reasignar
Lleva un valor de un intervalo a otro (con límite opcional).
in Valor: El valor.
in De mín.: El inicio del intervalo de entrada.
in De máx.: El fin del intervalo de entrada.
in Para mín.: La salida en el inicio.
in Para máx.: La salida en el fin.
out Value: El valor reasignado.
@example AnimGraph.Parameter:Value > AnimGraph.MapRange:Valor; AnimGraph.MapRange:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.Compare
@tags comparar condicion mayor menor igual
Compara A con B (>, <, =, ≠, ≥, ≤) y da 1 o 0: dirige un Mezclar por booleano.
in A: El primer valor.
in B: El segundo valor.
out Value: 1 cuando la comparación es verdadera.
@example AnimGraph.Parameter:Value > AnimGraph.Compare:A; AnimGraph.Compare:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.Logic
@tags logica y o no booleano
Y, O, NO y O exclusivo de dos booleanos (distinto de 0 es verdadero).
in A: El primer booleano.
in B: El segundo booleano.
out Value: El resultado (1 o 0).
@example AnimGraph.Parameter:Value > AnimGraph.Logic:A; AnimGraph.Logic:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.Time
@tags tiempo del grafo segundos fotogramas
El tiempo del grafo en segundos o en fotogramas.
out Value: El tiempo.
@example AnimGraph.Time:Value > AnimGraph.ClipAtTime:Tempo; AnimGraph.ClipAtTime:Pose > AnimGraph.Output:Pose

@node AnimGraph.Smooth
@tags suavizar valor muelle amortiguar
Sigue el valor de entrada con un muelle críticamente amortiguado: quita los saltos de un parámetro.
in Valor: El valor seguido.
in Tempo (s): Cuánto tarda en alcanzarlo.
out Value: El valor suavizado.
@example AnimGraph.Parameter:Value > AnimGraph.Smooth:Valor; AnimGraph.Smooth:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.Oscillator
@tags oscilador seno onda triangulo cuadrada
Una onda en el tiempo (seno, triángulo o cuadrada): balanceos y movimientos repetidos.
in Frequência: Ciclos por segundo.
in Amplitude: La altura de la onda.
in Fase: Desplaza la onda en el tiempo.
out Value: El valor de la onda.
@example AnimGraph.Oscillator:Value > AnimGraph.TransformBone:Rotação Z; AnimGraph.RestPose:Pose > AnimGraph.TransformBone:Pose; AnimGraph.TransformBone:Pose > AnimGraph.Output:Pose

# ---------------------------------------------------------------- Simulación

@node TlSimNodeShapePrimitive
@tags forma primitiva esfera caja cilindro cono toro capsula emisor colisionador
Crea un objeto con una forma simple que usa un emisor o un colisionador. El objeto es del nodo: muévelo, gíralo y escálalo en la vista 3D; borrar el nodo borra el objeto.
in _shape: La forma: Esfera, Caja, Cilindro, Cono, Toro o Cápsula. El gas usa la forma exacta, sin pasar por la malla.
out Shape: La forma, para un Emisor o un Colisionador.
- Varias formas pueden entrar en el mismo emisor.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeShapeObject
@tags forma objeto malla curva escena emisor colisionador
Usa una malla o curva que ya está en la escena como forma. El objeto sigue siendo tuyo: el nodo solo apunta a él, así que valen la animación, la armadura y los modificadores.
out Shape: La forma del objeto, para un Emisor o un Colisionador.
- Un personaje animado como forma de un Colisionador empuja el humo, el líquido y el terreno.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeLiquid:Colliders; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeShapeParticles
@tags forma particulas sistema esferas gas chispas estela
Las partículas de un objeto como forma: el gas sale de una pequeña esfera alrededor de cada partícula viva (estelas de humo, chispas que arden).
in particle_radius: El radio de la esfera alrededor de cada partícula.
out Shape: Las esferas de las partículas, para un Emisor.
@example TlSimNodeShapeParticles:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeGasEmitter
@tags emisor gas humo fuego llama combustible calor temperatura rafaga explosion
Emite humo, calor, combustible y llama dentro de las formas conectadas, en cada paso de la simulación de gas.
in Shapes: Las formas de donde sale el gas.
in mode: Cómo lo emitido se junta con lo que ya hay en la celda: Sumar, Máximo o Definir.
in density: Cuánto humo por segundo.
in temperature: Cuánto calor (el calor sube y hace subir el humo).
in fuel: Combustible: arde donde pasa la ignición del nodo Combustión y se vuelve llama, calor y humo.
in flame: Llama emitida directamente (sin combustible).
in velocity_normal: Velocidad hacia fuera de la superficie de la forma.
in velocity_factor: Cuánto de la velocidad del propio objeto pasa al gas (un objeto que se mueve arrastra el humo).
in velocity: Una velocidad inicial fija, en m/s.
in velocity_influence: Cuánto las velocidades de arriba sustituyen la del gas en la celda.
in surface_thickness: El grosor de la capa emitida cuando la forma es una malla abierta.
in noise: Cuánto varía la emisión en el espacio (manchas en vez de un bloque liso).
in noise_scale: El tamaño de las manchas del ruido.
in expansion: Empuja el gas hacia fuera al emitir (un soplo, el inicio de una explosión).
in frame_start: El primer fotograma en que emite.
in frame_end: El último fotograma (0 = hasta el final).
in burst_interval: Emite en ráfagas cada tantos segundos (0 = sin parar).
in burst_duration: Cuánto dura cada ráfaga.
out Emitter: El emisor, para una Simulación de gas.
- Combustible con Expansión y una ráfaga corta da una explosión.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeCombustion:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidEmitter
@tags emisor liquido agua llenar fuente grifo caudal viscosidad
Pone líquido en la simulación desde las formas conectadas: llena el volumen una vez (un bloque de agua que cae) o emite sin parar (un grifo, una fuente).
in Shapes: Las formas de donde sale el líquido.
in flow_behavior: Continuo (emite en cada paso) o Llenar una vez (solo en el primer fotograma).
in flow_source: Desde el volumen de la forma o solo desde la superficie.
in surface_distance: El grosor de la capa cuando el origen es la superficie.
in use_initial_velocity: Activa la velocidad inicial de abajo.
in initial_velocity: La velocidad con que sale el líquido, en m/s.
in normal_factor: Velocidad hacia fuera de la superficie de la forma.
in source_factor: Cuánto de la velocidad del objeto pasa al líquido.
in flow_viscosity: La viscosidad de este líquido (0 = la de la simulación): miel y lava salen espesas de una fuente y agua de otra.
in flow_lifetime: Cuántos segundos vive cada partícula de líquido (0 = siempre).
out Emitter: El emisor, para una Simulación de líquido.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidEmitter:Shapes; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidDrain
@tags drenaje desague salida liquido quitar
Quita de la simulación el líquido que entra en las formas conectadas (un desagüe, el borde de una piscina que rebosa).
in Shapes: Las formas que quitan el líquido.
in flow_source: Por el volumen de la forma o solo por la superficie.
in surface_distance: El grosor de la capa cuando el origen es la superficie.
out Emitter: El drenaje, conectado a la entrada de emisores de la Simulación de líquido.
- Una fuente y un drenaje juntos mantienen el líquido corriendo sin llenar el dominio.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidDrain:Shapes; TlSimNodeLiquidDrain:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeParticleEmitter
@tags emisor particulas chispas lluvia cantidad vida
Pone un sistema de partículas en cada malla conectada y lo mantiene con estos ajustes.
in Shapes: Las mallas que emiten.
in count: Cuántas partículas en total.
in frame_start: El fotograma en que empiezan a nacer.
in frame_end: El fotograma en que dejan de nacer.
in lifetime: Cuántos fotogramas vive cada partícula.
in lifetime_random: Cuánto varía la vida de una partícula a otra.
in normal_factor: La velocidad hacia fuera de la superficie.
in factor_random: Una velocidad aleatoria sumada.
in particle_size: El tamaño de las partículas.
in size_random: Cuánto varía el tamaño.
out Emitter: El emisor, para una Simulación de partículas.
@example TlSimNodeShapeObject:Shape > TlSimNodeParticleEmitter:Shapes; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters; TlSimNodeForceWind:Force > TlSimNodeParticles:Forces

@node TlSimNodeForceNoise
@tags fuerza ruido turbulencia agitar campo
Un campo de fuerza de turbulencia: un vacío que agita el gas, el líquido, el terreno y las partículas a su alrededor.
in strength: La fuerza de la agitación.
in size: El tamaño de los remolinos.
in flow: Cuánto el campo lleva el medio consigo (como un flujo) en vez de solo acelerarlo.
in seed: Cambia el patrón de la turbulencia.
out Force: La fuerza, para la entrada Fuerzas de una simulación.
- La misma fuerza puede entrar en varias simulaciones.
@example TlSimNodeForceNoise:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForceWind
@tags fuerza viento soplar direccion campo
Una fuerza constante en la dirección Z del vacío que crea el nodo: gira el vacío en la vista 3D para cambiar la dirección.
in strength: La fuerza del viento.
in flow: Cuánto el viento lleva el medio consigo (como una corriente de aire).
in noise: Variación aleatoria del viento (ráfagas).
out Force: La fuerza, para la entrada Fuerzas de una simulación.
@example TlSimNodeForceWind:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForceVortex
@tags fuerza vortice remolino tornado girar campo
Hace girar lo que está alrededor del eje Z del vacío: tornados, remolinos de humo, agua girando en un desagüe.
in strength: La fuerza del giro (negativa gira al revés).
in flow: Cuánto el vórtice lleva el medio consigo.
out Force: La fuerza, para la entrada Fuerzas de una simulación.
@example TlSimNodeForceVortex:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForcePoint
@tags fuerza puntual atraer repeler explosion campo
Una fuerza desde el punto del vacío: repele (fuerza positiva) o atrae (negativa).
in strength: La fuerza; negativa atrae.
in falloff_power: Cuánto cae la fuerza con la distancia (0 = igual en todas partes, 2 = como la gravedad).
in use_max_distance: Limita la fuerza a una distancia.
in distance_max: La distancia máxima.
out Force: La fuerza, para la entrada Fuerzas de una simulación.
@example TlSimNodeForcePoint:Force > TlSimNodeParticles:Forces; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters

@node TlSimNodeForceDrag
@tags fuerza arrastre resistencia del aire frenar campo
Frena el movimiento cerca del vacío, como la resistencia del aire.
in damping: La parte lineal del arrastre (proporcional a la velocidad).
in strength: La parte cuadrática (crece con el cuadrado de la velocidad: frena más lo que va rápido).
out Force: La fuerza, para la entrada Fuerzas de una simulación.
@example TlSimNodeForceDrag:Force > TlSimNodeParticles:Forces; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters

@node TlSimNodeCollider
@tags colisionador obstaculo bloquear recipiente flotar adhesion
Las formas conectadas bloquean el gas, el líquido, el terreno y las partículas. Las formas animadas o deformadas por una armadura empujan el medio.
in Shapes: Las formas que colisionan.
in _friction: Cuánto se pega el medio al deslizarse por la superficie.
in _thickness: Un grosor extra alrededor de la superficie.
in _adhesion: Cuánto se pega el líquido y escurre despacio (y moja la superficie).
in _buoyancy: La forma es un cuerpo rígido que flota: el líquido la empuja y ella empuja el líquido.
in _invert: La forma es un recipiente: el líquido queda dentro de ella.
in _planar: La forma es fina (una hoja, un plano): colisiona por los dos lados.
out Collider: El colisionador, para la entrada Colisionadores de una simulación.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeLiquid:Colliders; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters

@node TlSimNodeCombustion
@tags combustion quemar ignicion llama humo explosion combustible
Cómo arde el combustible en el gas: la temperatura de ignición, la velocidad de la combustión y lo que produce.
in ignition_temperature: La temperatura a partir de la cual arde el combustible.
in burn_rate: Cuánto combustible arde por segundo.
in heat_release: El calor que suelta la combustión.
in flame_gain: Cuánta llama produce la combustión.
in smoke_gain: Cuánto humo produce la combustión.
in expansion: Cuánto se expande el gas al arder (alto = explosión).
out Modifier: El modificador, para la entrada Modificadores de la Simulación de gas.
@example TlSimNodeCombustion:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeDissipation
@tags disipacion desaparecer enfriar humo llama decaimiento
Cuánto desaparecen por segundo el humo, el calor, la llama y el combustible.
in temperature_cooling: Cuánto se enfría el calor por segundo.
in smoke_dissipation: Cuánto humo desaparece por segundo.
in flame_dissipation: Cuánta llama desaparece por segundo (alto = llamas cortas).
in fuel_dissipation: Cuánto desaparece el combustible no quemado.
in velocity_damping: Frena el movimiento del gas.
out Modifier: El modificador, para la entrada Modificadores de la Simulación de gas.
@example TlSimNodeDissipation:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeTurbulence
@tags turbulencia vorticidad ruido curl detalle gas
El detalle fino del gas: la vorticidad realza los remolinos y un ruido curl los crea donde hay humo o calor.
in vorticity: Realza los remolinos que la simulación ya tiene.
in noise_strength: La fuerza del ruido.
in noise_scale: El tamaño del ruido.
in noise_speed: Qué tan rápido cambia el ruido en el tiempo.
in noise_octaves: Capas de detalle del ruido.
in noise_mask: Cuánto queda el ruido solo donde hay humo o calor (1) o vale en todo el dominio (0).
out Modifier: El modificador, para la entrada Modificadores de la Simulación de gas.
@example TlSimNodeTurbulence:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeWhitewater
@tags whitewater espuma salpicaduras burbujas olas crestas
Salpicaduras, espuma y burbujas donde el líquido rompe: partículas blancas emitidas por el aire atrapado y las crestas de las olas.
in ww_spray: Emite salpicaduras (en el aire).
in ww_foam: Emite espuma (en la superficie).
in ww_bubbles: Emite burbujas (dentro del líquido).
in ww_trapped_air_rate: Cuánto se emite donde el líquido atrapa aire (turbulencia).
in ww_wave_crest_rate: Cuánto se emite en las crestas de las olas.
in ww_lifetime_min: La vida mínima de cada partícula.
in ww_lifetime_max: La vida máxima.
in ww_max: El máximo de partículas, en millones.
out Modifier: El modificador, para la entrada Modificadores de la Simulación de líquido.
@example TlSimNodeWhitewater:Modifier > TlSimNodeLiquid:Modifiers; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidSurface
@tags superficie malla liquido suavizar resolucion
La malla de la superficie del líquido, hecha en cada fotograma a partir de las partículas.
in mesh_on: Hace la malla (desactivado: solo las partículas).
in mesh_scale: La resolución de la malla, en veces la rejilla de la simulación.
in mesh_radius: El radio de cada partícula al armar la superficie (mayor = superficie más llena y lisa).
in mesh_smooth: Pasadas de suavizado de la superficie.
in mesh_smooth_vertices: Pasadas de relajación de los vértices.
in mesh_dilate: Infla (positivo) o encoge la superficie.
out Modifier: El modificador, para la entrada Modificadores de la Simulación de líquido.
@example TlSimNodeLiquidSurface:Modifier > TlSimNodeLiquid:Modifiers; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeGas
@tags simulacion gas fuego humo explosion dominio volumen voxel
Simula fuego, humo y explosiones en un dominio: un objeto Volumen que crea el nodo (mueve y escala la caja en la vista 3D). Los emisores ponen el gas, las fuerzas y los colisionadores lo mueven, los modificadores dicen cómo arde y desaparece.
in Emitters: Los emisores de gas.
in Forces: Los campos de fuerza.
in Colliders: Los colisionadores.
in Modifiers: Combustión, Disipación y Turbulencia.
in voxel_size: El tamaño de cada celda, en metros (menor = más detalle y más lento).
in max_resolution: El límite de celdas en el lado mayor.
in adaptive: La rejilla sigue solo donde hay gas (más rápido).
in closed_walls: Qué paredes del dominio retienen el gas.
in device: Dónde simular: Automático (GPU cuando la hay), CPU o GPU.
in buoyancy_heat: Cuánto hace subir el calor al gas.
in buoyancy_density: Cuánto pesa el humo y baja.
in gravity_scale: Multiplica la gravedad de la escena.
in wind: Un viento constante en todo el dominio.
in time_scale: Acelera o desacelera la simulación.
in substeps: Pasos por fotograma (más = más estable con gas rápido).
in fire_color: El color de la llama en el material: Natural, Caliente, Explosión, Azul, Verde o Morado.
in smoke_color: El color del humo en el material.
in frame_start: El primer fotograma simulado.
in frame_end: El último fotograma simulado.
out Simulation: La simulación, para un Material o un Exportar.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquid
@tags simulacion liquido agua miel lava flip apic dominio viscosidad
Simula líquidos (agua, miel, lava...) por FLIP/APIC dentro de una caja que crea el nodo: mueve y escala el dominio en la vista 3D.
in Emitters: Los emisores y drenajes de líquido.
in Forces: Los campos de fuerza.
in Colliders: Los colisionadores.
in Modifiers: Whitewater y Superficie del líquido.
in resolution: Celdas en el lado mayor del dominio.
in borders: Qué paredes del dominio retienen el líquido.
in use_gpu: Simula en la GPU.
in flip_ratio: La mezcla entre FLIP (más vivo, salpicaduras) y APIC (más calmado).
in particles_per_axis: Partículas por celda en cada eje.
in use_viscosity: Activa la viscosidad (miel, lava, pasta de dientes).
in viscosity: La viscosidad en m²/s (agua: 0,000001).
in surface_tension: Tira de la superficie hacia gotas redondas.
in time_scale: Acelera o desacelera la simulación.
in display: Lo que muestra la vista: Superficie, Partículas o Ambas.
in frame_start: El primer fotograma simulado.
in frame_end: El último fotograma simulado.
out Simulation: La simulación, para un Material o un Exportar.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidEmitter:Shapes; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeTerrain
@tags terreno deformable arena tierra barro nieve grava rastros mpm
Un terreno de arena, tierra, barro o nieve que se hunde, empuja y escurre donde lo tocan los colisionadores (una criatura saliendo de la tierra, huellas en la nieve). El nodo crea el terreno.
in Forces: Los campos de fuerza.
in Colliders: Lo que toca el terreno.
in material: Arena, Arena mojada, Tierra, Barro, Nieve o Grava (ajusta todo lo de abajo).
in mode: Partículas (el terreno se mueve de verdad) o Rastros (solo marca la superficie, mucho más ligero).
in cell_size: El tamaño de las celdas, en metros.
in friction_angle: El ángulo en que el material deja de escurrir.
in cohesion: Cuánto se mantienen juntos los granos (terrones, paredes en pie).
in wetness: La humedad (oscurece y lo vuelve más cohesivo).
in adhesion: Cuánto se pega el material a lo que sale de él (barro en las patas).
in active_depth: Hasta qué profundidad despierta el terreno cuando algo lo toca.
in elasticity: En el modo Rastros: cuánto vuelve la marca.
in compaction: En el modo Rastros: cuánto se compacta el material en vez de irse a los lados.
in frame_start: El primer fotograma simulado.
in frame_end: El último fotograma simulado.
out Simulation: La simulación, para un Material o un Exportar.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeTerrain:Colliders; TlSimNodeTerrain:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeParticles
@tags simulacion particulas fisica newtoniana masa arrastre gravedad
La física de las partículas de los emisores conectados (millones, en la GPU).
in Emitters: Los emisores de partículas.
in Forces: Los campos de fuerza.
in Colliders: Los colisionadores.
in physics_type: Ninguna (las partículas quedan donde nacen) o Newtoniana.
in mass: La masa de cada partícula.
in drag_factor: La resistencia del aire.
in brownian_factor: Un movimiento aleatorio (polvo, polen).
in damping: Frena la velocidad.
in ew.gravity: Cuánto actúa la gravedad de la escena.
in subframes: Pasos extra entre fotogramas (las partículas rápidas colisionan mejor).
out Simulation: La simulación.
@example TlSimNodeShapeObject:Shape > TlSimNodeParticleEmitter:Shapes; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters; TlSimNodeParticles:Simulation > TlSimNodeExport:Simulation

@node TlSimNodeMaterial
@tags material shader dominio editor de shader salida
El material del dominio de la simulación (gas o líquido). Ábrelo en el Editor de shader para editar los nodos de fuego, humo o agua.
in Simulation: La simulación cuyo dominio recibe el material.
@example TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters

@node TlSimNodeExport
@tags exportar openvdb vdb ply archivos salida
Graba los fotogramas de la simulación en archivos para otros programas (EmberGen, LiquiGen, Houdini, Blender).
in Simulation: La simulación grabada.
in _format: OpenVDB (el gas y la superficie del líquido), PLY de partículas o PLY con whitewater.
- La ruta acepta // (la carpeta del .tlend) y #### (el número del fotograma).
@example TlSimNodeLiquid:Simulation > TlSimNodeExport:Simulation; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters

# ---------------------------------------------------------------- Multitud

@node TlCrowdNodeAgent
@tags multitud crowd agente personaje armature objeto peso variacion escala color tiempo eje root motion
Un tipo de agente de la multitud: un personaje (una armature con sus mallas y actions) o cualquier objeto (una maleta, un carrito). Varias multitudes pueden usar el mismo personaje; los agentes se hacen a partir de él, sin copiar nada en la escena.
in Anim Graph: El anim graph de multitud de este tipo (estados quieto / caminando / corriendo). Sin él el agente queda en la pose de reposo.
in weight: La parte de este tipo entre los tipos de la simulación (pesos 1 y 3: un cuarto y tres cuartos).
in radius: El radio personal (m): el espacio que el desvío y las paredes guardan alrededor del agente.
in root_motion: Usa el root motion de los clips (el hueso raíz que camina) para mover al agente; apagado, la velocidad lo mueve y el clip se reproduce en el lugar.
in scale_min: La menor escala sorteada.
in scale_max: La mayor escala sorteada.
in speed_mult: Multiplica las velocidades del Movimiento para este tipo.
in color_var: Cuánto se aclara u oscurece el color de cada agente.
in hue_var: Cuánto gira el matiz de cada agente (ropa de colores distintos).
in time_offset: Hasta cuántos segundos cada agente empieza sus clips adelantado (nadie camina al paso).
in forward: El eje hacia donde mira el personaje en el archivo (por defecto +X).
in up: El eje hacia arriba del personaje (por defecto +Z).
in Materials: Las Variaciones de material de este tipo (piel, ropa, cabello: los colores de cada agente).
out Agent: El tipo, para la entrada Agentes de una Simulación de multitud.
- Los clips se vuelven una caché de poses: cada fotograma de cada clip se deforma una vez; la vista mezcla las poses en la GPU y el render usa las mismas.
- El root motion se quita de las poses (el clip se reproduce en el lugar) y se guarda: al repetir el ciclo el agente sigue caminando, sin volver atrás.
@example TlCrowdNodeAnimGraph:Anim Graph > TlCrowdNodeAgent:Anim Graph; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeAnimGraph
@tags multitud anim graph animgraph estados quieto caminar correr blend space transicion velocidad pies deslizar
El AnimGraph de un tipo de agente: el mismo AnimGraph de Tlender (máquina de estados, transiciones con condiciones, blend spaces, clips aleatorios), ejecutado por agente. La multitud define los parámetros speed (m/s), moving, turn (rad/s) y random (0..1, fijo por agente).
in fit_speed: La reproducción sigue la velocidad real del agente (tasa = velocidad / velocidad del clip), para que los pies no se deslicen.
in rate_min: La menor tasa de reproducción al seguir la velocidad.
in rate_max: La mayor tasa de reproducción.
out Anim Graph: El grafo, para la entrada Anim graph de un Tipo de agente.
- Nuevo crea un grafo de locomoción con las actions del personaje encontradas por el nombre (idle / walk / run, parado / andar / correr): Quieto <-> Locomoción por la velocidad y un blend space 1D de caminar y correr en las velocidades del root motion.
- Editar abre el grafo en el editor AnimGraph (la pestaña Crowd ya tiene uno).
@example TlCrowdNodeAnimGraph:Anim Graph > TlCrowdNodeAgent:Anim Graph; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeDistribute
@tags multitud distribuir esparcir area malla superficie curva camino cantidad espaciado semilla orientacion
Dónde nacen los agentes: en un área rectangular, en la superficie de una malla o a lo largo de una curva (con un ancho), con un espaciado mínimo entre ellos.
in mode: Área, Superficie de malla o A lo largo de la curva.
in count: Cuántos agentes.
in spacing: La menor distancia entre dos agentes al nacer (m).
in seed: Otra semilla, otros lugares.
in center: El centro del área.
in size: El tamaño del área (X e Y).
in width: El ancho de la franja alrededor de la curva.
in facing: Hacia dónde miran al nacer: Aleatoria, Por el movimiento, Ángulo fijo o A lo largo de la curva.
in angle: El ángulo fijo (desde +X).
out Distribution: La distribución, para la entrada Distribución de la simulación.
- Nadie nace dentro de un Repelente con No nacer dentro.
@example TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeGround
@tags multitud suelo terreno relieve raycast proyectar alinear normal escalon
El terreno: cada agente nace y camina sobre la malla elegida, siguiendo el relieve (un rayo hacia abajo en cada paso).
in align: Cuánto se inclina el agente con la normal del suelo (0: siempre de pie).
in offset: Una altura sumada.
in step: El escalón más alto que el agente sube de una vez.
out Ground: El suelo, para la entrada Suelo de la simulación.
@example TlCrowdNodeGround:Ground > TlCrowdNodeSimulation:Ground; TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution

@node TlCrowdNodeMove
@tags multitud movimiento direccion objetivo camino vagar velocidad correr aceleracion giro llegada
Hacia dónde caminan los agentes y a qué velocidad: en una dirección, hasta un objetivo (cualquier objeto, también animado), a lo largo de un camino (una curva, cada agente en su carril) o vagando.
in mode: Dirección, Objetivo, Camino o Vagar.
in direction: La dirección (modo Dirección).
in speed: La velocidad al caminar (m/s).
in speed_var: La variación de la velocidad entre los agentes.
in run_share: La parte de los agentes que corre.
in run_speed: La velocidad de los que corren.
in accel: La aceleración (frenar es dos veces más rápido).
in turn: Cuánto gira el agente por segundo.
in arrive: La distancia en la que desacelera y se detiene (objetivo, fin del camino).
in wander: Un desvío suave y aleatorio del rumbo.
out Behavior: El comportamiento, para la entrada Comportamientos de la simulación.
- La velocidad va al parámetro speed del anim graph: quieto, caminando y corriendo cambian solos.
@example TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeAvoid
@tags multitud desviar colision vecinos anticipacion separacion rvo orca
Los agentes anticipan el encuentro con los vecinos (el tiempo hasta la colisión) y se desvían antes, manteniendo una distancia.
in neighbor_dist: Hasta dónde mira cada agente a sus vecinos.
in horizon: Con cuántos segundos de antelación reacciona.
in strength: La fuerza del desvío.
in separation: El empujón entre agentes que casi se tocan.
in max_neighbors: Cuántos vecinos considera cada agente.
in method: ORCA (RVO2: cada agente elige la velocidad más cercana a la que quiere fuera de los obstáculos de velocidad de los vecinos, por programación lineal; el valor por defecto) o Fuerzas predictivas (el desvío de la 0.10).
out Behavior: El comportamiento.
@example TlCrowdNodeAvoid:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeRepeller
@tags multitud repelente evitar fuente obstaculo zona prohibida nacer esfera caja
Un objeto donde ningún agente nace y del que todos se desvían al caminar o correr (una fuente, un escenario, un área cerrada). El objeto puede estar animado.
in shape: Esfera (el radio) o Caja (el tamaño y la rotación del objeto).
in radius: El radio de la esfera (0: el tamaño del objeto).
in margin: La distancia en la que empieza el desvío.
in strength: La fuerza del desvío.
in no_spawn: Ningún agente nace dentro.
in steer: Los agentes se desvían y nunca entran.
out Behavior: El comportamiento.
@example TlCrowdNodeRepeller:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeObstacles
@tags multitud paredes obstaculos rayos raycast muro edificio colision deslizar
Paredes y obstáculos: cada agente lanza rayos hacia adelante en la escena (las mallas de una colección, o todas las visibles menos el suelo, los agentes y los repelentes), se desvía antes y, si aún choca, se desliza por la pared sin atravesarla.
in look_ahead: Hasta dónde miran los rayos (m).
in margin: La distancia que guarda de la pared.
in strength: La fuerza del desvío.
in height: La altura de los rayos sobre los pies (las rampas y escalones por debajo no cuentan).
out Behavior: El comportamiento.
@example TlCrowdNodeObstacles:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeSimulation
@tags multitud simulacion crowd agentes cache bake intervalo subpasos viewport render
Una multitud: los tipos de agente, dónde nacen, el suelo y los comportamientos. Se simula fotograma a fotograma con la línea de tiempo (caché en memoria, la barra de la línea de tiempo), salta a cualquier fotograma y se dibuja en la viewport y se renderiza en los path tracers y en Tiempo real.
in Agents: Los tipos de agente (varios).
in Distribution: Dónde nacen.
in Ground: El terreno.
in Behaviors: Movimiento, Desviarse de los demás, Repelentes, Paredes y obstáculos (varios).
in start: El primer fotograma (los agentes nacen en él).
in end: El último fotograma simulado.
in substeps: Pasos por fotograma (multitudes rápidas y densas).
in seed: La semilla de la multitud.
in show_viewport: Se ve en la viewport.
in show_render: Se ve en el render.
in display: La parte de los agentes dibujada en la viewport (escenas enormes).
in lod1: A partir de esta distancia de la vista, la malla más ligera (LOD 1).
in lod2: A partir de esta, la aún más ligera (LOD 2).
in impostors: Los agentes lejanos como impostores: una tarjeta con el personaje visto desde 16 ángulos, en el fotograma del clip.
in impostor_dist: A partir de esta distancia, impostores.
in disk: El bake va a archivos en la carpeta del nodo ('//': la carpeta del .tlend); al abrir, la multitud se lee de ellos sin simular. Liberar borra los archivos.
- Bake guarda todos los fotogramas y congela la multitud hasta Liberar; Limpiar empieza de nuevo.
@example TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents; TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavmesh
@tags multitud navmesh navegacion campo de flujo flow field camino laberinto pared relieve rampa escalon pendiente objetivo
El suelo transitable de la multitud como una cuadrícula (la navmesh): por celda la altura del Suelo y su pendiente, bloqueada donde es demasiado empinada, donde una pared sube entre un escalón y la Altura libre, en los repelentes y en las regiones prohibidas. Cada objetivo tiene un campo de flujo: el coste de caminar desde cualquier celda hasta él (el relieve, las regiones y la cercanía de las paredes cuentan) y una dirección por celda, recta al objetivo donde está a la vista. Los agentes siguen el campo y llegan rodeando paredes, laberintos y colinas, subiendo rampas.
in cell: El tamaño de una celda (m). Más pequeña: pasos más estrechos, más memoria y tiempo.
in agent_radius: El radio de los agentes: los pasos más estrechos que él cuestan mucho (solo se usan si no hay otro camino).
in slope: La pendiente máxima transitable.
in step: El escalón más alto entre dos celdas vecinas.
in height: La altura libre: una pared por debajo de ella (encima de un escalón) bloquea la celda.
in choice: Qué objetivo elige cada agente: El más cercano (por el coste del camino, dividido por el peso del objetivo) o Sorteado por el peso.
in wall_cost: Cuánto más cuesta caminar cerca de las paredes (los agentes van por el medio).
in wall_dist: Hasta qué distancia de las paredes vale ese coste.
in padding: El margen alrededor del área del suelo (o de la distribución y los objetivos).
in repellers: Los repelentes también bloquean la navmesh.
in show: Muestra la navmesh en la viewport (verde transitable, naranja estrecho o caro, rojo las paredes, azul los objetivos).
in show_flow: Muestra las flechas del flujo de cada objetivo.
out Behavior: El comportamiento, para Comportamientos de la simulación.
- Con un Movimiento en modo Objetivo, el objetivo del Movimiento es el primero de la navmesh; los Objetivos de navegación suman otros.
- Con la navmesh, las paredes que conoce también empujan a los agentes (el nodo Paredes y obstáculos sigue valiendo).
@example TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavGoal:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavGoal
@tags multitud objetivo navegacion destino region llegar vagar peso navmesh
Un destino de los agentes por la navmesh: un objeto (su punto, con un radio) o una malla (con Radio 0: su área vista desde arriba). Varios objetivos reparten la multitud por peso o por distancia (el nodo Navmesh elige). Un objetivo animado se sigue: su campo de flujo se rehace cuando cambia de celda.
in weight: El peso del objetivo: más agentes van a él.
in radius: El radio de llegada (m); 0 con una malla: el área de la malla.
in arrive: Qué hacen al llegar: Parar, o Vagar por ahí (sin salir del área).
out Behavior: El comportamiento, para Comportamientos de la simulación.
- Sin nodo Movimiento, los agentes caminan hasta los objetivos con la velocidad por defecto del Movimiento.
@example TlCrowdNodeNavGoal:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavRegion
@tags multitud region navegacion coste prohibida cesped area evitar navmesh
Un área del suelo (una malla vista desde arriba, como un plano, o la caja de un empty) que los agentes evitan: Coste mayor multiplica el coste de atravesarla (la rodean si compensa), Prohibida la bloquea (nadie entra ni nace en ella).
in mode: Coste mayor o Prohibida.
in cost: Cuántas veces más cuesta atravesarla.
out Behavior: El comportamiento, para Comportamientos de la simulación.
@example TlCrowdNodeNavRegion:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeFootIK
@tags multitud ik pies pie suelo escalon rampa inclinado cadera piernas apoyar terreno
Los pies de los personajes apoyados en el suelo: la simulación encuentra el suelo bajo cada pie, y las piernas (las cadenas muslo, espinilla y pie halladas en la armature) se resuelven por IK de dos huesos hasta él; la cadera baja hasta el pie más bajo y el pie apoyado se inclina con el suelo. Vale en la viewport (hasta la distancia), en el render y en la exportación.
in weight: Cuánto del IK se aplica.
in pelvis: Cuánto puede bajar la cadera (m).
in align: Cuánto se inclina el pie apoyado con el suelo.
in lift: Cuánto puede subir un pie (m).
in distance: Hasta qué distancia de la vista se hace el IK en la viewport (más lejos, las piernas como en la animación).
out Behavior: El comportamiento, para Comportamientos de la simulación.
@example TlCrowdNodeFootIK:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeGround:Ground > TlCrowdNodeSimulation:Ground

@node TlCrowdNodeFlee
@tags multitud huir peligro fuego humo agua ola liquido temperatura nivel navmesh correr panico simulacion
La multitud huye del fuego y del agua de las simulaciones de la escena. En cada fotograma el node lee la temperatura de los dominios de fuego y humo y el nivel de los dominios de líquido y arma un mapa de peligro en el suelo. Con una Navmesh, el peligro se vuelve coste y los caminos rodean el fuego; cerca del peligro, el agente corre lejos de él y, cuando queda atrás, vuelve a lo que estaba haciendo. Funciona también en una multitud parada, sin node de Movimiento.
in fire: Huir del fuego y del humo caliente (dominios de Fuego y humo).
in temperature: La temperatura del gas a partir de la cual es peligroso (1 es una llama).
in water: Huir del agua (dominios de Líquido).
in depth: La profundidad del agua sobre el suelo a partir de la cual es peligrosa (m).
in distance: Desde cuántos metros se ve el peligro.
in sense: Qué tan pronto reacciona el agente: 1 reacciona en cuanto ve el peligro, 0 solo cuando está en él.
in speed: La velocidad de la carrera al huir (m/s).
in calm: Durante cuántos segundos sigue corriendo después de que el peligro queda atrás.
in cost: Cuánto encarece el peligro el camino en la navmesh (0: los caminos no cambian).
out Behavior: El comportamiento, para la entrada Comportamientos de la simulación.
@example TlCrowdNodeFlee:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeMatVar
@tags multitud variacion material color piel ropa cabello paleta matiz saturacion valor semilla aleatorio
Los colores de un material variando por agente, iguales en la viewport, en los path tracers (CPU y GPU) y en Tiempo real: tonos de piel, colores de cabello, una paleta o una variación de matiz, saturación y valor. El color de cada agente viene de su semilla; el material sigue siendo el mismo (una textura se tiñe).
in mode: Matiz, saturación y valor; Tonos de piel; Colores de cabello; o Paleta.
in hue: Cuánto varía el matiz (1: el círculo entero).
in saturation: Cuánto varía la saturación.
in value: Cuánto varía el valor (claro / oscuro).
in mix: Cuánto el color de la paleta (piel, cabello, paleta) sustituye al del material.
in seed: Otra semilla, otros colores.
in count: Cuántos colores de la paleta.
in color1: Un color de la paleta.
in color2: Un color de la paleta.
in color3: Un color de la paleta.
in color4: Un color de la paleta.
out Variation: La variación, para la entrada Variaciones de material de un Tipo de agente.
- Sin material elegido, la variación vale para todos los materiales del tipo que no tienen una variación propia.
@example TlCrowdNodeMatVar:Variation > TlCrowdNodeAgent:Materials; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

# ---------------------------------------------------------------- Geometría (Geometry Nodes)
@node Geo.NodeGroupInput
@tags geometria geometry nodes entrada grupo modificador malla
La geometría que llega al modificador Geometry Nodes: la malla del objeto después de los modificadores de arriba de la pila. Es el comienzo de todo árbol de geometría.
out Geometry: La geometría de entrada, para los nodes que la cambian o directo a la Salida del grupo.
- Un grupo nuevo (Nuevo en el modificador o en el editor Nodes de geometría) ya viene con la Entrada conectada a la Salida: la malla pasa como llegó.
@example Geo.NodeGroupInput:Geometry > Geo.NodeGroupOutput:Geometry

@node Geo.NodeGroupOutput
@tags geometria geometry nodes salida grupo modificador resultado
Lo que devuelve el modificador Geometry Nodes: la geometría conectada aquí se vuelve la malla evaluada del objeto (lo que ven el viewport, el render y los exportadores).
in Geometry: La geometría final.
- Sin nada conectado, el resultado es una malla vacía, como en Blender.
@example Geo.NodeGroupInput:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeViewer
@tags geometria visor viewer vista previa hoja de calculo spreadsheet depurar
Muestra la geometría conectada en el viewport y en la Hoja de cálculo en lugar del resultado del modificador, para ver lo que hace un node del medio del árbol. Ctrl+Mayús+clic en un node conecta su primera salida de geometría al Visor (y crea uno si el árbol no tiene); Ctrl+Mayús+clic en el propio Visor lo enciende y lo apaga.
in Geometry: La geometría mostrada.
prop Mostrar na viewport: Apagado, el viewport vuelve a mostrar la Salida del grupo.
- El render (F12) siempre usa la Salida del grupo.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > GeometryNodeViewer:Geometry

@node GeometryNodeTransform
@tags geometria transformar mover girar escalar traslacion rotacion escala
Mueve, gira y escala la geometría entera: los puntos de la malla, de las curvas y de la nube de puntos, las transformaciones de las instancias y la caja de los volúmenes. El orden es el de Blender: escala, luego rotación (Euler XYZ), luego traslación.
in Geometry: La geometría.
in Translation: Cuánto mover (m).
in Rotation: La rotación en grados (X, Y, Z).
in Scale: La escala en cada eje.
out Geometry: La geometría transformada.
- Con los valores en reposo (0, 0, 1) la geometría pasa como llegó, sin copia.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeJoinGeometry
@tags geometria unir juntar join combinar
Une en una sola las geometrías conectadas a la entrada, en el orden en que se hicieron las conexiones: las mallas se vuelven una malla, las curvas, los puntos, las instancias y los volúmenes se suman. Un atributo que falta en una parte queda en cero en ella.
in Geometry: Las geometrías (varias conexiones).
out Geometry: La geometría unida.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > GeometryNodeJoinGeometry:Geometry

@node GeometryNodeInputPosition
@tags geometria campo posicion position punto
Un campo: la posición de cada elemento de la geometría que lo lee — de los puntos; de las aristas, caras y splines, el centro (el promedio de los puntos); de las instancias, el origen.
out Position: La posición de cada elemento.
@example GeometryNodeInputPosition:Position > GeometryNodeSetPosition:Position; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputIndex
@tags geometria campo indice index numero
Un campo: el número de cada elemento en su dominio, desde cero (0, 1, 2...).
out Index: El índice.
@example GeometryNodeInputIndex:Index > GeometryNodeStoreNamedAttribute:Value; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputNormal
@tags geometria campo normal direccion superficie
Un campo: la normal de cada elemento — de las caras; de los vértices, el promedio de las caras alrededor ponderado por el ángulo de la esquina; de las aristas y esquinas, el promedio de los vértices. Fuera de una malla: +Z.
out Normal: La normal (longitud 1).
@example GeometryNodeInputNormal:Normal > GeometryNodeSetPosition:Offset; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputNamedAttribute
@tags geometria campo atributo nombre leer named attribute
Un campo: lee un atributo de la geometría por el nombre, en el dominio de quien lo pide (un atributo de cara leído en los puntos se vuelve el promedio de las caras). Sin el atributo, cero y Existe falso.
prop Tipo de dado: Float, Entero, Booleano, Vector o Color.
out Attribute: El valor (Float, Entero, Booleano).
out Attribute_001: El valor (Vector, Color).
out Exists: Verdadero (1) cuando la geometría tiene el atributo.
- El nombre va en el campo de texto del node.
@example GeometryNodeInputNamedAttribute:Attribute > GeometryNodeStoreNamedAttribute:Value; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSetPosition
@tags geometria establecer posicion set position mover desplazar campo
Cambia la posición de los puntos (de la malla, de las curvas, de la nube de puntos) y los orígenes de las instancias: cada elemento seleccionado va a Posición más Desplazamiento, los dos evaluados por elemento.
in Geometry: La geometría.
in Selection: Qué elementos cambian (un campo; 1 todos).
in Position: La nueva posición (un campo); sin conexión, la posición actual.
in Offset: Se suma a la posición (un campo).
out Geometry: La geometría con los puntos movidos.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSetPosition:Geometry; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeStoreNamedAttribute
@tags geometria guardar atributo nombre store named attribute campo
Guarda un campo como atributo de la geometría: evaluado en el dominio elegido, con el nombre y el tipo elegidos, en cada componente que tiene ese dominio. Donde la Selección es falsa queda el valor anterior (o cero).
prop Tipo de dado: Float, Entero, Booleano, Vector o Color.
prop Domínio: Punto, Arista, Cara, Esquina de cara, Spline o Instancia.
in Geometry: La geometría.
in Selection: Dónde guardar (un campo; 1 en todos).
in Value: El valor (Float, Entero, Booleano).
in Value_001: El valor (Vector, Color).
out Geometry: La geometría con el atributo.
- Los atributos de punto, esquina y cara llegan a la malla del objeto: el node Atributo de los materiales los lee por el nombre.
@example Geo.NodeGroupInput:Geometry > GeometryNodeStoreNamedAttribute:Geometry; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node TlenderGeometryNodeWrangle
@tags geometria wrangle expresion codigo script por elemento punto atributo ruido
Ejecuta una expresión corta en cada elemento del dominio elegido, compilada antes de ejecutarse y repartida entre todos los núcleos. Lee y escribe la posición (@P) y atributos (@nombre); lee la normal (@N), el número del elemento (@index), cuántos son (@count) y las entradas A, B y V. Ejemplo: @P.z += noise(@P * 4) - 0.5 mueve cada punto por el ruido.
prop Domínio: Punto, Arista, Cara, Esquina de cara, Spline o Instancia (@P solo se escribe en Punto e Instancia).
in Geometry: La geometría.
in Selection: Qué elementos cambian (un campo; 1 todos).
in A: Un número (un campo) que la expresión lee como A.
in B: Un número (un campo) que la expresión lee como B.
in V: Un vector (un campo) que la expresión lee como V.
out Geometry: La geometría con los puntos y atributos cambiados.
- Comandos separados por punto y coma: variable = valor, @atributo = valor, y también += -= *= /= y un componente (.x .y .z o .r .g .b).
- Números y vectores: vec(x, y, z) crea un vector; un número junto a un vector vale en los tres componentes. Las comparaciones, && || ! y el ternario (c ? a : b) dan 1 o 0.
- Funciones: sin, cos, tan, asin, acos, atan, atan2, sqrt, abs, sign, floor, ceil, fract, exp, log, pow, min, max, clamp, mix, length, normalize, dot, cross, distance, vec, noise (la Textura de ruido, Factor), vnoise (su Color como vector) y rand (un número entre 0 y 1 a partir de un número o vector). PI es la constante.
- Un atributo nuevo es Float o Vector según el primer valor que recibe; uno que ya existe guarda el tipo. Los errores dicen la columna y dejan pasar la malla.
- No existe en Blender: en un archivo .blend aparece en el informe de nodes no soportados.
@example Geo.NodeGroupInput:Geometry > TlenderGeometryNodeWrangle:Geometry; TlenderGeometryNodeWrangle:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInstanceOnPoints
@tags geometria instancia instanciar pontos instance on points copiar espalhar
Pone una instancia de la geometría Instancia en cada punto seleccionado (de la malla, de la nube y de las curvas), con la rotación y la escala de cada punto. La salida solo tiene las instancias; los atributos de los puntos pasan a ellas.
in Points: Los puntos donde van las instancias.
in Selection: Qué puntos reciben una instancia (un campo; 1 todos).
in Instance: La geometría instanciada (compartida, no copiada).
in Rotation: La rotación de cada instancia (Euler XYZ, un campo).
in Scale: La escala de cada instancia (un campo).
out Instances: Las instancias.
@example GeometryNodeMeshLine:Mesh > GeometryNodeInstanceOnPoints:Points; GeometryNodeInstanceOnPoints:Instances > Geo.NodeGroupOutput:Geometry

@node GeometryNodeDistributePointsOnFaces
@tags geometria distribuir pontos faces scatter espalhar aleatorio densidade semente
Esparce puntos al azar sobre las caras seleccionadas de la malla: en promedio Densidad puntos por metro cuadrado, cada triángulo con su propia secuencia aleatoria según la Semilla. La misma semilla da los mismos puntos.
prop Método: Aleatorio (el Poisson Disk todavía no).
in Mesh: La malla.
in Selection: En qué caras (un campo; 1 todas).
in Density: Puntos por metro cuadrado.
in Seed: Cambia los lugares sorteados.
out Points: La nube de puntos.
out Normal: La normal de la cara de cada punto (un campo).
out Rotation: La rotación que lleva +Z a la normal (un campo, Euler XYZ).
- Los puntos no son los de Blender (otro sorteo); la cantidad media es la misma.
@example GeometryNodeMeshGrid:Mesh > GeometryNodeDistributePointsOnFaces:Mesh; GeometryNodeDistributePointsOnFaces:Points > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshGrid
@tags geometria malha primitiva grade grid plano
Una rejilla plana de cuadriláteros en el plano XY, centrada en el origen.
in Size X: El ancho.
in Size Y: El largo.
in Vertices X: Vértices a lo largo de X.
in Vertices Y: Vértices a lo largo de Y.
out Mesh: La rejilla.
@example GeometryNodeMeshGrid:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCube
@tags geometria malha primitiva cubo caixa box
Una caja centrada en el origen, con tantos vértices como se quiera en cada lado.
in Size: El tamaño en X, Y y Z.
in Vertices X: Vértices a lo largo de X.
in Vertices Y: Vértices a lo largo de Y.
in Vertices Z: Vértices a lo largo de Z.
out Mesh: La caja.
@example GeometryNodeMeshCube:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshUVSphere
@tags geometria malha primitiva esfera uv sphere
Una esfera de segmentos (alrededor) y anillos (de polo a polo).
in Segments: Las divisiones alrededor.
in Rings: Las divisiones de polo a polo.
in Radius: El radio.
out Mesh: La esfera.
@example GeometryNodeMeshUVSphere:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshIcoSphere
@tags geometria malha primitiva icoesfera ico sphere triangulos
Una esfera de triángulos iguales: Subdivisiones 1 es el icosaedro (con los polos en el eje Z, como el de Blender); cada nivel divide los triángulos en cuatro.
in Radius: El radio.
in Subdivisions: 1 el icosaedro; cada nivel más divide cada triángulo en cuatro.
out Mesh: La esfera.
@example GeometryNodeMeshIcoSphere:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCylinder
@tags geometria malha primitiva cilindro cylinder
Un cilindro de pie en el eje Z, centrado en el origen.
prop Tipo de tampa: Ninguno, N-gono (una cara) o Abanico de triángulos (un vértice en el centro).
in Vertices: Vértices alrededor.
in Side Segments: Anillos de caras en el lado.
in Radius: El radio.
in Depth: La altura.
out Mesh: El cilindro.
@example GeometryNodeMeshCylinder:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCone
@tags geometria malha primitiva cone tronco cone
Un cono de pie en el eje Z con la base en z = 0 (como el de Blender): con el Radio superior cero, una punta; mayor que cero, un tronco.
prop Tipo de tampa: Ninguno, N-gono (una cara) o Abanico de triángulos (un vértice en el centro).
in Vertices: Vértices alrededor.
in Side Segments: Anillos de caras en el lado.
in Radius Top: El radio arriba (0: la punta).
in Radius Bottom: El radio abajo.
in Depth: La altura.
out Mesh: El cono.
@example GeometryNodeMeshCone:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshLine
@tags geometria malha primitiva linha line vertices arestas
Vértices en línea unidos por aristas: el primero en el Inicio, cada uno el Desplazamiento después del anterior.
in Count: Cuántos vértices.
in Start Location: Dónde está el primero.
in Offset: El paso de uno al siguiente.
out Mesh: La línea.
@example GeometryNodeMeshLine:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCircle
@tags geometria malha primitiva circulo circle anel
Un anillo de vértices en el plano XY.
prop Tipo de tampa: Ninguno, N-gono (una cara) o Abanico de triángulos (un vértice en el centro).
in Vertices: Vértices alrededor.
in Radius: El radio.
out Mesh: El círculo.
@example GeometryNodeMeshCircle:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurvePrimitiveLine
@tags geometria curva primitiva linha reta line
Una curva recta de dos puntos, del Inicio al Fin.
in Start: El primer punto.
in End: El último punto.
out Curve: La curva.
@example GeometryNodeCurvePrimitiveLine:Curve > GeometryNodeCurveToMesh:Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurvePrimitiveCircle
@tags geometria curva primitiva circulo circle fechada perfil
Una curva cerrada en círculo en el plano XY (buen perfil para Curva a malla).
in Resolution: Cuántos puntos.
in Radius: El radio.
out Curve: La curva.
@example GeometryNodeCurvePrimitiveCircle:Curve > GeometryNodeCurveToMesh:Profile Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurveToMesh
@tags geometria curva malha varrer sweep perfil tubo curve to mesh
Barre la Curva de perfil a lo largo de cada curva y crea una malla: la X del perfil va en la normal de la curva, la Y en la binormal (la normal llevada de punto a punto sin torcer). Sin perfil, la malla son las aristas de la curva.
in Curve: Las curvas que recorre el perfil.
in Profile Curve: La sección (cada curva suya se vuelve un tubo).
in Scale: La escala del perfil en cada punto (un campo).
in Fill Caps: Cierra las puntas de una curva abierta cuando el perfil es cerrado.
out Mesh: La malla.
@example GeometryNodeCurvePrimitiveCircle:Curve > GeometryNodeCurveToMesh:Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeExtrudeMesh
@tags geometria malha extrudar extrude faces arestas vertices
Extruye los vértices, aristas o caras seleccionados por el Desplazamiento (sin conexión, la normal) por la Escala del desplazamiento. Caras: una a una (Individual) o como regiones (los bordes reciben lados; los vértices interiores solo se mueven).
prop Modo: Vértices (una arista nueva cada uno), Aristas (un cuadrilátero cada una) o Caras.
in Mesh: La malla.
in Selection: Qué extruir (un campo en el dominio del modo).
in Offset: Hacia dónde (un campo; sin conexión, la normal).
in Offset Scale: Cuánto (multiplica el Desplazamiento; un campo).
in Individual: Cada cara sola en lugar de regiones.
out Mesh: La malla extruida.
out Top: Las caras de arriba (un campo de cara; modo Caras).
out Side: Las caras de los lados (un campo de cara; modo Caras).
@example Geo.NodeGroupInput:Geometry > GeometryNodeExtrudeMesh:Mesh; GeometryNodeExtrudeMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSubdivideMesh
@tags geometria malha subdividir subdivide dividir faces
Divide cada cara en cuadriláteros (una vez por nivel) sin suavizar: la forma queda igual.
in Mesh: La malla.
in Level: Cuántas veces.
out Mesh: La malla subdividida.
- Los atributos todavía no pasan por la subdivisión.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSubdivideMesh:Mesh; GeometryNodeSubdivideMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSubdivisionSurface
@tags geometria malha subdivisao suavizar catmull clark subsurf
Subdivide y suaviza (Catmull-Clark), como el modificador Subdivision Surface, en la superficie límite.
in Mesh: La malla.
in Level: Cuántas veces.
out Mesh: La malla suavizada.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSubdivisionSurface:Mesh; GeometryNodeSubdivisionSurface:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshBoolean
@tags geometria malha booleano boolean uniao diferenca intersecao cortar
Intersección, unión o diferencia de mallas cerradas, con el solucionador exacto del modificador Booleano.
prop Operação: Intersección, Unión o Diferencia (la Malla 1 menos las otras).
in Mesh 1: La primera malla.
in Mesh 2: Las otras (varias conexiones juntas).
out Mesh: El resultado.
@example GeometryNodeMeshCube:Mesh > GeometryNodeMeshBoolean:Mesh 1; GeometryNodeMeshBoolean:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSwitch
@tags geometria chave switch escolher condicao se
Pasa la entrada Verdadero cuando el Interruptor está activado, si no la Falso. De números y vectores acepta campos (elige por elemento); de geometría, solo se evalúa la elegida.
prop Tipo: Float, Vector o Geometría.
in Switch: El interruptor (un campo para números y vectores).
in False: El número con el interruptor apagado.
in True: El número con el interruptor encendido.
in False_001: El vector con el interruptor apagado.
in True_001: El vector con el interruptor encendido.
in False_002: La geometría con el interruptor apagado.
in True_002: La geometría con el interruptor encendido.
out Output: El número elegido.
out Output_001: El vector elegido.
out Output_002: La geometría elegida.
@example GeometryNodeSwitch:Output_002 > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCaptureAttribute
@tags geometria capturar atributo capture guardar campo
Evalúa un campo en la geometría (en el dominio elegido) y guarda el valor en ella: la salida Atributo lee ese valor aun después de que la geometría cambie (una normal capturada antes de mover los puntos sigue siendo la de antes).
prop Tipo de dado: Float o Vector.
prop Domínio: Dónde evaluar y guardar: Punto, Arista, Cara, Esquina de cara, Spline o Instancia.
in Geometry: La geometría.
in Value: El campo (Float).
in Value_001: El campo (Vector).
out Geometry: La geometría con el valor guardado.
out Attribute: El valor guardado (Float).
out Attribute_001: El valor guardado (Vector).
@example Geo.NodeGroupInput:Geometry > GeometryNodeCaptureAttribute:Geometry; GeometryNodeCaptureAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeRealizeInstances
@tags geometria realizar instancias realize copias reais
Cambia las instancias por copias reales de sus geometrías (movidas por la transformación de cada una), unidas con el resto de la geometría.
in Geometry: La geometría con instancias.
out Geometry: La geometría sin instancias.
- Los atributos de las instancias todavía no pasan a las copias.
@example GeometryNodeInstanceOnPoints:Instances > GeometryNodeRealizeInstances:Geometry; GeometryNodeRealizeInstances:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeRepeatInput
@tags geometria repeticao repeat zona loop laco iteracao
Comienzo de una zona de repetición (viene con la Salida de la repetición, en pareja): los nodes entre las dos corren Iteraciones veces, y la geometría de cada vuelta entra en la siguiente.
in Iterations: Cuántas vueltas (0: la geometría pasa).
in Item_0: La geometría de la primera vuelta.
out Iteration: El número de la vuelta, desde 0.
out Item_0: La geometría de esta vuelta.
@example Geo.NodeGroupInput:Geometry > GeometryNodeRepeatInput:Item_0

@node GeometryNodeRepeatOutput
@tags geometria repeticao repeat zona loop saida
Fin de una zona de repetición: recibe la geometría de cada vuelta y, después de la última, la pasa adelante.
in Item_0: La geometría al final de la vuelta.
out Item_0: La geometría después de todas las vueltas.
@example GeometryNodeRepeatOutput:Item_0 > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSimulationInput
@tags geometria simulacao simulation zona quadro tempo estado
Comienzo de una zona de simulación (viene con la Salida de la simulación): en el primer fotograma de la escena la geometría que entra; en los siguientes, la que dio la zona en el fotograma anterior. Los fotogramas calculados se guardan (pestaña Simulación, Simulaciones de la escena; Limpiar cachés empieza de nuevo).
in Item_0: La geometría del primer fotograma.
out Delta Time: El tiempo desde el fotograma anterior en segundos (0 en el primero).
out Item_0: El estado del fotograma anterior.
- Cambiar el árbol empieza de nuevo desde el primer fotograma; un salto hacia adelante calcula los fotogramas intermedios.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSimulationInput:Item_0

@node GeometryNodeSimulationOutput
@tags geometria simulacao simulation zona saida estado pular
Fin de una zona de simulación: el estado de este fotograma, guardado para el siguiente.
in Skip: Activado: el estado queda como estaba (la zona no corre).
in Item_0: El nuevo estado.
out Item_0: El estado de este fotograma.
@example GeometryNodeSimulationOutput:Item_0 > Geo.NodeGroupOutput:Geometry
