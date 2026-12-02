# Referência de nodes do Tlender (português). Formato em src/docs_nodes.h.
# Cada node: @node <idname>, um parágrafo do que faz, in/out/prop dos sockets que pedem explicação, dicas (-),
# notas (>) e um @example (Node:saída > Node:entrada; ...). Sockets sem linha própria usam as de "@node *".

@node *
in Vector: As coordenadas onde o node é lido. Sem ligação: as coordenadas Gerado do objeto (texturas procedurais) ou o mapa UV (imagens).
in Normal: A normal usada no sombreamento. Sem ligação, a normal da superfície; ligue um Mapa normal ou um Relevo para detalhes.
in Tangent: A direção da anisotropia na superfície. Sem ligação, a tangente da superfície (pela UV).
in Color: A cor.
in Roughness: A rugosidade: 0 é liso como um espelho, 1 é fosco.
in IOR: O índice de refração (vidro 1,5; água 1,333; diamante 2,42).
in Fac: O fator: 0 não muda nada, 1 aplica o efeito inteiro.
in Factor: O fator: 0 não muda nada, 1 aplica o efeito inteiro.
in Strength: A intensidade.
in Scale: A escala do padrão: valores maiores deixam o padrão menor e mais repetido.
in Density: A densidade do meio: valores maiores deixam o volume mais opaco.
in Anisotropy: A direção do espalhamento: negativo espalha para trás, 0 por igual, positivo para frente.
in Distortion: Deforma as coordenadas com ruído antes de ler o padrão.
in Detail: Quantas camadas (oitavas) de detalhe fino são somadas.
in Randomness: Quanto as células se afastam de uma grade regular (0 = grade, 1 = aleatório).
in Bump: Força do relevo que o próprio material cria.
in Wetness: Umidade: escurece a cor, deixa a superfície lisa e com brilho de água.
in Time: O tempo da animação: ligue a uma key ou a um driver para animar.
in Shader: Um shader (BSDF, emissão ou volume).
in Shader_001: O segundo shader.
in Image: A imagem de entrada.
in Alpha: O alfa (opacidade): 0 transparente, 1 opaco.
in Mask: A máscara: onde o efeito vale (1) ou não (0).
in Value: O valor de entrada.
in X: A componente X.
in Y: A componente Y.
in Z: A componente Z.
in Emission Strength: A intensidade da luz emitida.
in Emission Color: A cor da luz emitida.
in Absorption Color: A cor absorvida pelo meio (a luz que atravessa perde essa cor).
in Temperature: A temperatura em Kelvin.
in Pose: A pose que chega (de um clipe, mistura ou outro node de pose).
in Alfa: Quanto o node vale: 0 deixa a pose que chega como está, 1 aplica o efeito inteiro.
in Interpolation: Como os pixels são lidos depois de transformar: Mais próximo (blocos), Bilinear (suave), Bicúbica (mais nítida) ou Anisotrópica.
in Extension X: O que aparece fora da imagem na horizontal: Recortar (transparente), Estender (repete a borda) ou Repetir (ladrilha).
in Extension Y: O que aparece fora da imagem na vertical: Recortar, Estender ou Repetir.
in Sun Position: A posição do sol na imagem (0 a 1 em X e Y).
in Size: O tamanho do efeito.
in Type: O tipo de operação (as opções estão abaixo).
out BSDF: O shader de superfície: ligue à Superfície da Saída do material ou a um Misturar/Somar shader.
out Volume: O shader de volume: ligue à entrada Volume da Saída do material.
out Color: A cor resultante.
out Fac: O valor resultante (em geral de 0 a 1), bom para máscaras e para a Rampa de cor.
out Vector: O vetor resultante.
out Value: O valor resultante.
out Result: O resultado.
out Image: A imagem resultante.
out Alpha: O alfa (opacidade) resultante.
out Normal: A normal resultante: ligue à entrada Normal de um shader.
out Height: A altura do padrão: ligue a um Relevo ou ao Deslocamento.
out Random: Um número aleatório de 0 a 1 por célula (ou por elemento), para variar a cor ou o tamanho.
out Distance: A distância ao ponto ou à borda mais próxima.
out Mask: A máscara resultante (0 a 1).
out Pose: A pose calculada, para outro node de pose ou para a Pose de saída.
prop Distribuição: O modelo de microfacetas: Multiscatter GGX conserva a energia em superfícies ásperas (não escurece), GGX é o clássico.
prop Interpolação: Como os pontos entre amostras são calculados.
prop Extensão: O que acontece fora do intervalo.
prop Emissão: O que a emissão do material faz: Ilumina a cena (como no Blender, a superfície é uma luz), Só aparece (vista pela câmera e em reflexos, sem iluminar nada) ou Só aparece, com sombra (e as sombras das luzes a escurecem: a filmagem do Recorte na câmera).
prop Espaço de cor: sRGB para cores (fotos, texturas de cor); Non-Color para dados (normais, rugosidade, máscaras).
prop Tipo: O tipo do node (as opções estão ao lado).
prop Modo: O espaço de cor ou o modo de operação.
prop Operação: A operação calculada (as opções estão ao lado).
prop Limitar: Prende o resultado entre 0 e 1.
prop Espaço: Em que espaço os vetores estão.
prop Eixo: O eixo ao longo do qual o padrão se estica.
prop Inverter: Inverte o sentido do efeito.

# ---------------------------------------------------------------- Shader: Entrada

@node ShaderNodeTexCoord
@tags coordenadas uv gerado objeto camera janela reflexao mapeamento
Dá as coordenadas do ponto sombreado em vários espaços, para ligar no Vetor de texturas (quase sempre passando por um Mapeamento).
out Generated: Coordenadas de 0 a 1 dentro da caixa do objeto (sem deformar): o padrão das texturas procedurais.
out Normal: A normal no espaço do objeto.
out UV: O mapa UV da malha (padrão das imagens).
out Object: A posição no espaço do objeto (em metros): a textura acompanha o objeto e não estica com a escala da caixa.
out Camera: A posição no espaço da câmera.
out Window: A posição na tela (0 a 1), para efeitos presos à imagem.
out Reflection: A direção refletida, para mapas de ambiente falsos.
@example ShaderNodeTexCoord:Object > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeNewGeometry
@tags geometria posicao normal tangente incidente face de tras backfacing
Dá dados geométricos do ponto sombreado em espaço do mundo.
out Position: A posição do ponto no mundo.
out Normal: A normal de sombreamento (suave ou facetada).
out Tangent: A tangente da superfície.
out True Normal: A normal geométrica do triângulo, sem a suavização.
out Incoming: A direção de onde vem o raio (para a câmera, nos raios de câmera).
out Backfacing: 1 quando o raio acerta a face de trás, 0 na da frente: bom para materiais de dois lados.
out Pointiness: o quanto o vértice é uma ponta: 0,5 no plano, mais nas quinas que saem, menos nos cantos que entram (como no Cycles; calculado por vértice: a malha precisa de vértices onde o desgaste aparece). Com um Color Ramp, faz o desgaste das quinas.
@example ShaderNodeNewGeometry:Backfacing > ShaderNodeMixShader:Fac; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader_001

@node ShaderNodeObjectInfo
@tags objeto informacoes aleatorio indice localizacao cor
Dá dados do objeto ao qual o material pertence: variar a cor de cópias do mesmo material com o Aleatório.
out Location: A posição da origem do objeto no mundo.
out Color: A cor do objeto (Propriedades > Objeto > Exibição na viewport); numa partícula, a cor dela.
out Object Index: O índice do objeto (pass index).
out Random: Um número de 0 a 1 diferente para cada objeto, fixo entre quadros.
@example ShaderNodeObjectInfo:Random > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeLightPath
@tags caminho de luz raio camera sombra difuso profundidade truques
Diz que tipo de raio está sombreando o ponto (1 sim, 0 não), para truques como luz que não aparece na câmera ou vidro que deixa a sombra passar.
out Is Camera Ray: 1 para raios saindo da câmera (o que se vê direto).
out Is Shadow Ray: 1 para raios de sombra (vendo se a luz chega).
out Is Diffuse Ray: 1 depois de um salto difuso.
out Is Glossy Ray: 1 depois de um salto brilhante (reflexos).
out Is Singular Ray: 1 depois de um salto perfeitamente liso (espelho, vidro liso).
out Is Reflection Ray: 1 depois de uma reflexão.
out Is Transmission Ray: 1 depois de atravessar uma superfície (vidro).
out Ray Length: O comprimento do raio até este ponto (espessura dentro de vidro, por exemplo).
out Ray Depth: Quantos saltos o caminho já deu.
out Diffuse Depth: Quantos saltos difusos.
out Glossy Depth: Quantos saltos brilhantes.
out Transparent Depth: Quantas superfícies transparentes atravessou.
out Transmission Depth: Quantas transmissões (vidro) atravessou.
@example ShaderNodeLightPath:Is Camera Ray > ShaderNodeMixShader:Fac; ShaderNodeBsdfTransparent:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeFresnel
@tags fresnel borda angulo reflexao
Dá a fração de luz refletida por um dielétrico pelo ângulo de visão (0 de frente, até 1 nas bordas): misture vidros ou brilhos à mão.
in IOR: O índice de refração que dá a curva.
out Fac: A refletância de Fresnel no ângulo de visão.
@example ShaderNodeFresnel:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeLayerWeight
@tags peso de camada fresnel frontal facing borda
Dá fatores que dependem do ângulo de visão, para materiais em camadas (verniz, efeito de borda).
in Blend: Desloca a curva: valores maiores deixam a borda mais larga.
out Fresnel: Um Fresnel com a mistura no lugar do IOR.
out Facing: 0 olhando de frente, 1 de lado (rasante): bom para brilho de borda (rim).
@example ShaderNodeLayerWeight:Facing > ShaderNodeMixShader:Fac; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGB
@tags cor constante rgb
Uma cor constante, escolhida no próprio node, para ligar em várias entradas ao mesmo tempo.
out Color: A cor escolhida.
@example ShaderNodeRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeValue
@tags valor numero constante
Um número constante, editado no node, para ligar em várias entradas (um controle comum para várias texturas).
out Value: O número escolhido.
@example ShaderNodeValue:Value > ShaderNodeTexNoise:Scale; ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeUVMap
@tags mapa uv coordenadas
Dá as coordenadas do mapa UV da malha (o Tlender tem um mapa UV por malha).
out UV: As coordenadas UV.
@example ShaderNodeUVMap:UV > ShaderNodeTexChecker:Vector; ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAttribute
@tags atributo umidade espuma velocidade idade grupo de vertices simulacao
Lê um atributo da malha pelo nome (os que as simulações gravam: wetness, foam, velocity, age, depth...), um grupo de vértices, ou o mapa UV. Atributo que não existe dá zero.
prop Fonte: Pelo nome (o campo abaixo do node) ou o Mapa UV.
out Color: O atributo como cor.
out Vector: O atributo como vetor.
out Fac: O atributo como número (a média de uma cor).
out Alpha: O alfa do atributo (1 quando não tem).
- Num objeto Volume, o mesmo node lê uma grade pelo nome (density, temperature, flame...).
@example ShaderNodeAttribute:Fac > TlShaderNodeWetness:Wetness; TlShaderNodeWetness:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetness:Roughness > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVertexColor
@tags atributo de cor cor de vertice vertex color
Lê um atributo de cor da malha pelo nome (vazio: o primeiro atributo de cor).
out Color: A cor do atributo.
out Alpha: O alfa do atributo.
@example ShaderNodeVertexColor:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAmbientOcclusion
@tags oclusao de ambiente ao sujeira cantos
No Blender calcula a oclusão de ambiente por raios. No Tlender é uma aproximação: AO é sempre 1 e a cor passa como está.
prop Interior: Mede a oclusão para dentro da superfície (o Blender usa para objetos finos).
prop Só local: Só o próprio objeto oclui.
in Color: A cor que sai multiplicada pela oclusão.
in Distance: Até onde os raios procuram obstáculos.
out Color: A cor de entrada vezes a oclusão.
out AO: A oclusão: 1 aberto, 0 fechado.
@example ShaderNodeAmbientOcclusion:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBevel
@tags chanfro bevel arestas arredondadas
No Blender arredonda as arestas vivas no sombreamento. No Tlender a normal passa como está (use o modificador Chanfro na geometria).
in Radius: O raio do arredondamento.
out Normal: A normal arredondada.
@example ShaderNodeBevel:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeWireframe
@tags aramado wireframe arestas
No Blender dá 1 perto das arestas dos triângulos. No Tlender dá sempre 0.
prop Tamanho em pixels: A largura em pixels da tela, não em unidades do mundo.
in Size: A largura da linha.
out Fac: 1 sobre as arestas, 0 no resto.
@example ShaderNodeWireframe:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeEmission:Emission > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeHairInfo
@tags hair cabelo fio raiz ponta interceptacao
Dá dados do fio de hair sombreado: variar a cor da raiz à ponta e entre os fios.
out Is Strand: 1 nos fios de hair, 0 nas superfícies.
out Intercept: A posição ao longo do fio: 0 na raiz, 1 na ponta.
out Length: O comprimento do fio.
out Thickness: A espessura do fio no ponto.
out Tangent Normal: A normal do fio virada para a câmera.
out Random: Um número de 0 a 1 por fio.
out Root UV: A UV da superfície onde o fio nasce (ler a textura da pele na raiz).
out Surface Color: A cor do material da superfície na raiz (modo Cor da superfície do hair).
@example ShaderNodeHairInfo:Intercept > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfHairPrincipled:Color; ShaderNodeBsdfHairPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeParticleInfo
@tags particula idade vida velocidade indice cor
Dá dados da partícula que é desenhada (esferas e objetos instanciados): a cor pela idade, por exemplo.
out Index: O número da partícula.
out Random: Um número de 0 a 1 por partícula.
out Age: A idade em quadros.
out Lifetime: O tempo de vida em quadros (Idade / Tempo de vida vai de 0 a 1).
out Location: A posição da partícula.
out Size: O tamanho da partícula.
out Velocity: A velocidade.
out Angular Velocity: A velocidade de rotação.
out Color: A cor do módulo Cor ao longo da vida (senão a do objeto).
@example ShaderNodeParticleInfo:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumeInfo
@tags volume fumaca fogo densidade temperatura chama grade
Lê as grades de um objeto Volume (simulação de fumaça ou arquivo VDB).
out Color: A grade de cor da fumaça.
out Density: A densidade.
out Flame: A chama (0 a 1).
out Temperature: A temperatura.
@example ShaderNodeVolumeInfo:Density > ShaderNodeVolumePrincipled:Density; ShaderNodeVolumePrincipled:Volume > ShaderNodeOutputMaterial:Volume

# ---------------------------------------------------------------- Shader: Shader

@node ShaderNodeBsdfPrincipled
@tags principled pbr material metal plastico vidro pele subsuperficie revestimento verniz emissao
O shader de uso geral, o mesmo do Blender 4.x/5.x: um material físico em camadas (base difusa ou metálica, especular, transmissão, subsuperfície, revestimento, aveludado e emissão) que cobre quase todo material real com poucos controles.
in Base Color: A cor da superfície (difusa nos dielétricos, a cor do reflexo nos metais).
in Metallic: 0 = dielétrico (plástico, madeira, pele), 1 = metal. Valores no meio só nas transições (ferrugem, sujeira).
in Roughness: A rugosidade do reflexo: 0 espelho, 0,5 plástico acetinado, 1 fosco.
in IOR: O índice de refração do dielétrico (o reflexo de frente e a refração da transmissão).
in Alpha: A opacidade: 0 deixa a superfície invisível (recortes de folhas, cabelo em cartões).
in Diffuse Roughness: A rugosidade do difuso (Oren-Nayar): deixa materiais como argila e tecido mais planos de frente.
in Subsurface Weight: Quanto da luz entra e se espalha por dentro (pele, cera, mármore, leite).
in Subsurface Radius: Até onde a luz anda por dentro em cada canal (vermelho mais longe na pele).
in Subsurface Scale: Multiplica o raio: o tamanho do espalhamento em metros.
in Subsurface IOR: O índice de refração da camada de subsuperfície.
in Subsurface Anisotropy: A direção do espalhamento dentro do material.
in Specular IOR Level: Ajusta a força do reflexo dos dielétricos (0,5 = o IOR físico; 0 tira o reflexo).
in Specular Tint: Tinge o reflexo dos dielétricos (efeitos artísticos; na física é branco).
in Anisotropic: Estica o reflexo numa direção (metal escovado, cabelo).
in Anisotropic Rotation: Gira a direção da anisotropia (0 a 1 = uma volta).
in Transmission Weight: Quanto da luz atravessa como vidro: 1 com Rugosidade 0 é vidro transparente.
in Coat Weight: Uma camada de verniz por cima (carro, madeira envernizada).
in Coat Roughness: A rugosidade do verniz.
in Coat IOR: O índice de refração do verniz.
in Coat Tint: A cor do verniz (tinge o que está embaixo).
in Coat Normal: A normal do verniz (um relevo só na camada de cima).
in Sheen Weight: Um brilho aveludado nas bordas (tecido, pêssego).
in Sheen Roughness: A largura do aveludado.
in Sheen Tint: A cor do aveludado.
in Emission Color: A cor da luz que a superfície emite.
in Emission Strength: A intensidade da emissão (0 desliga; 1 = a cor emitida como está). A superfície vira luz e ilumina a cena.
in Thin Film Thickness: A espessura de uma película fina em nanômetros (bolha de sabão, óleo): cores iridescentes.
in Thin Film IOR: O índice de refração da película.
in Transmission Dispersion Scale: Quanto a transmissão separa as cores (0 = nada, 1 = o número de Abbe como está): arco-íris de prisma e o fogo do diamante.
in Transmission Dispersion Abbe Number: O número de Abbe do material: menor = mais dispersão (diamante 55, vidro comum 50 a 60, vidro flint 30, plástico 30 a 50).
- Para metal: Metálico 1 e a cor na Cor base. Para vidro: Transmissão 1 e Rugosidade 0.
- Texturas de dados (rugosidade, metálico) entram com o espaço de cor Non-Color.
prop Método da subsuperfície: Como a luz anda por dentro: Random Walk (o padrão: segue a luz dentro da malha), Random Walk (Skin) (para pele, usa o IOR da subsuperfície) ou Christensen-Burley (espalhamento mais curto e suave).
prop Método da subsuperfície: Random Walk (o padrão, preciso), Random Walk (Skin) (para pele: usa o IOR da subsuperfície) ou Christensen-Burley (mais rápido, mais suave).
@example ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfDiffuse
@tags difuso lambert oren nayar fosco
Reflexão difusa pura (Lambert; Oren-Nayar com rugosidade): superfícies totalmente foscas como giz ou papel.
in Roughness: 0 é Lambert; acima disso, Oren-Nayar (mais plano de frente, como argila).
@example ShaderNodeBsdfDiffuse:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfAnisotropic
@tags brilhante glossy espelho metal reflexo anisotropico
Reflexão especular (GGX): espelhos e metais quando usado sozinho; misturado, a camada de brilho de outros materiais.
in Anisotropy: Estica o reflexo ao longo da tangente (metal escovado).
in Rotation: Gira a direção da anisotropia.
@example ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfGlass
@tags vidro refracao transparente agua
Vidro: reflete e refrata conforme o Fresnel, com a cor tingindo o que atravessa.
in Color: A cor do vidro (multiplica a luz refletida e refratada).
in Anisotropy: Estica o brilho e o borrado da refração ao longo da tangente (vidro escovado, plástico riscado).
in Rotation: Gira a direção da anisotropia.
in Thin Film Thickness: A espessura de uma película fina sobre o vidro, em nanômetros: cores iridescentes no reflexo.
in Thin Film IOR: O índice de refração da película.
@example ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfRefraction
@tags refracao vidro lente agua transmissao
Só a parte refratada do vidro, sem reflexo e sem Fresnel: a luz atravessa inteira, tingida pela cor. Misture com um Brilhante por um Fresnel para montar o seu vidro.
in Color: A cor que tinge a luz que atravessa.
@example ShaderNodeBsdfRefraction:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfToon
@tags toon cartoon anime cel npr estilizado
Sombreamento de desenho animado: a luz dentro de um cone fica plana e corta seco na borda (ou suave, com Suave). Difuso para as faixas de sombra, Brilhante para o brilho em forma de mancha.
in Color: A cor da faixa iluminada.
in Size: O tamanho do cone de luz (1 = 90 graus): maior = mais área iluminada (Difuso) ou mancha de brilho maior (Brilhante).
in Smooth: A largura da passagem entre luz e sombra (0 = corte seco).
prop Componente: Difuso (a luz em volta da normal) ou Brilhante (em volta do reflexo).
- Para o visual de anime, some um Toon Difuso de Tamanho 0,5 com um Toon Brilhante de Tamanho 0,05 e use luzes simples.
@example ShaderNodeBsdfToon:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfMetallic
@tags metal metalico ouro cobre prata aluminio condutor
Um metal de verdade: reflete com o Fresnel de um condutor. Tonalidade F82 usa a cor de frente e a da borda; Condutor físico usa o IOR e a extinção medidos do metal (tabelas de n e k).
in Base Color: A cor do metal visto de frente (Tonalidade F82).
in Edge Tint: A cor do metal visto de lado, perto da borda (Tonalidade F82).
in IOR: A parte real do índice de refração complexo, por canal R, G, B (Condutor físico).
in Extinction: A parte imaginária (k) do índice, por canal (Condutor físico): quanto o metal absorve.
in Anisotropy: Estica o brilho ao longo da tangente (metal escovado).
in Rotation: Gira a direção da anisotropia.
in Thin Film Thickness: A espessura de uma película sobre o metal, em nanômetros (ainda não muda o metal: veja a nota do motor).
in Thin Film IOR: O índice de refração da película.
prop Fresnel: Tonalidade F82 (cores) ou Condutor físico (IOR e extinção).
@example ShaderNodeBsdfMetallic:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLayer
@tags camada layer verniz revestimento empilhar materialx
Põe um shader por cima de outro como camada de verdade: o de baixo recebe só a luz que o de cima deixa passar, sem somar energia a mais. Um Brilhante ou um Aveludado por cima vira verniz ou veludo sobre qualquer material; um shader opaco por cima cobre o de baixo onde a Cobertura manda.
in Coverage: Onde a camada de cima existe (0 = só o de baixo, 1 = a camada inteira). Ligue uma máscara para arranhões, poeira ou tinta descascada.
in Top: O shader de cima (verniz, aveludado, película ou outro material).
in Bottom: O shader de baixo, escurecido pelo que o de cima reflete.
out Shader: O material empilhado (ligue na Saída do material ou em outra camada).
- Diferente do Misturar shader, que divide a superfície entre dois materiais, a camada empilha: verniz sobre madeira, cera sobre pele, poeira sobre metal.
@example ShaderNodeBsdfAnisotropic:BSDF > TlShaderNodeLayer:Top; ShaderNodeBsdfDiffuse:BSDF > TlShaderNodeLayer:Bottom; TlShaderNodeLayer:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfTranslucent
@tags translucido folha papel abajur
Luz difusa que atravessa a superfície (folhas, papel, abajures): o lado de trás iluminado aparece na frente.
@example ShaderNodeBsdfTranslucent:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfTransparent
@tags transparente invisivel recorte alfa
Deixa a luz passar sem desviar, tingida pela cor: branco é invisível. Misture com outro shader por uma máscara para recortes.
in Color: A cor que filtra a luz (branco = totalmente transparente).
@example ShaderNodeTexChecker:Fac > ShaderNodeMixShader:Fac; ShaderNodeBsdfTransparent:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfSheen
@tags aveludado sheen tecido veludo
O brilho aveludado das microfibras (veludo, poeira): luz espalhada nas bordas. Some a uma base difusa.
in Roughness: A largura do brilho nas bordas.
@example ShaderNodeBsdfSheen:BSDF > ShaderNodeAddShader:Shader_001; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeAddShader:Shader; ShaderNodeAddShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeEmission
@tags emissao luz brilho neon lampada
Faz a superfície emitir luz: a malha vira uma luz que ilumina a cena (com amostragem de luz, como no Cycles).
in Strength: A intensidade: 1 mostra a cor como está; acima disso brilha e ilumina mais.
out Emission: O shader de emissão.
@example ShaderNodeBlackbody:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMixShader
@tags misturar shader mascara combinar
Mistura dois shaders pelo fator: 0 só o primeiro, 1 só o segundo. A energia total se mantém.
in Fac: Quanto do segundo shader: ligue uma máscara (textura, Fresnel, Peso de camada).
in Shader: O shader usado onde o fator é 0.
in Shader_001: O shader usado onde o fator é 1.
out Shader: A mistura.
@example ShaderNodeLayerWeight:Fresnel > ShaderNodeMixShader:Fac; ShaderNodeBsdfDiffuse:BSDF > ShaderNodeMixShader:Shader; ShaderNodeBsdfAnisotropic:BSDF > ShaderNodeMixShader:Shader_001; ShaderNodeMixShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeAddShader
@tags somar shader adicionar
Soma dois shaders: a luz dos dois junta (pode passar de 1: use para somar emissão a um material).
in Shader: O primeiro shader.
in Shader_001: O segundo shader.
out Shader: A soma.
@example ShaderNodeBsdfDiffuse:BSDF > ShaderNodeAddShader:Shader; ShaderNodeEmission:Emission > ShaderNodeAddShader:Shader_001; ShaderNodeAddShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumePrincipled
@tags volume principled fumaca nevoa fogo corpo negro
O volume de uso geral: espalhamento, absorção, emissão e o brilho de corpo negro (fogo) num node, para fumaça e névoa.
in Color: A cor do espalhamento (a cor da fumaça iluminada).
in Density: Quanto meio há por metro: 1 é uma névoa densa; ligue a grade density de um objeto Volume.
in Blackbody Intensity: Quanto da temperatura vira luz de corpo negro (fogo).
in Blackbody Tint: Tinge a luz do corpo negro.
in Temperature: A temperatura do corpo negro em Kelvin (1000 laranja escuro, 6500 branco).
@example ShaderNodeVolumePrincipled:Volume > ShaderNodeOutputMaterial:Volume

@node ShaderNodeVolumeAbsorption
@tags absorcao volume vidro colorido liquido
Um meio que só absorve luz (não espalha): líquidos e vidros grossos coloridos. Use com um vidro na Superfície.
in Color: A cor que sobra depois da absorção.
@example ShaderNodeVolumeAbsorption:Volume > ShaderNodeOutputMaterial:Volume; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVolumeScatter
@tags dispersao espalhamento volume nevoa neblina
Um meio que espalha a luz (névoa, poeira, nuvens): os raios de luz ficam visíveis.
in Color: A cor da luz espalhada.
@example ShaderNodeVolumeScatter:Volume > ShaderNodeOutputMaterial:Volume

@node ShaderNodeBsdfHairPrincipled
@tags hair cabelo principled chiang huang melanina pelo
O shader físico de cabelo e pelo (modelos Chiang e Huang do Cycles): reflexão, transmissão e reflexão secundária pelo fio.
prop Modelo: Chiang (fibra redonda, o clássico) ou Huang (fibra elíptica, com o campo próximo; bom para pelo de animal).
prop Parametrização: Como a cor é definida: Coloração direta (a Cor), Concentração de melanina (cabelo natural) ou Coeficiente de absorção.
in Color: A cor do cabelo (na coloração direta).
in Melanin: Quanta melanina: 0 loiro platinado, 0,5 castanho claro, 1 preto.
in Melanin Redness: A proporção de feomelanina: deixa o cabelo ruivo.
in Tint: Uma cor aplicada por cima (cabelo tingido).
in Absorption Coefficient: A absorção por canal (na parametrização por absorção).
in Aspect Ratio: A proporção da seção elíptica (Huang): 1 é redonda.
in Roughness: A rugosidade ao longo do fio (o espalhamento dos reflexos).
in Radial Roughness: A rugosidade em volta do fio.
in Coat: Um revestimento que deixa o pelo mais brilhante (pelo de animal).
in IOR: O índice de refração da fibra (1,55 para cabelo humano).
in Offset: A inclinação das cutículas: desloca os reflexos ao longo do fio.
in Random Color: Variação da melanina entre os fios.
in Random Roughness: Variação da rugosidade entre os fios.
in Random: O número aleatório por fio (sem ligação, o do próprio fio).
in R lobe: A força da reflexão primária (o brilho branco).
in TT lobe: A força da transmissão (luz que atravessa o fio).
in TRT lobe: A força da reflexão secundária (o brilho colorido).
@example ShaderNodeBsdfHairPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBsdfHair
@tags hair cabelo kajiya simples
O shader de cabelo simples (Kajiya-Kay do Blender): reflexão ou transmissão ao longo do fio, mais barato e menos físico.
prop Componente: Reflexão (o brilho do fio) ou Transmissão (luz atravessando).
in Offset: Desloca o brilho ao longo do fio.
in RoughnessU: A rugosidade ao longo do fio.
in RoughnessV: A rugosidade em volta do fio.
in Tangent: A direção do fio (sem ligação: a do próprio fio).
@example ShaderNodeBsdfHair:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBsdfHairToon
@tags hair toon anime estilizado cel faixas brilho anel
Cabelo estilizado (anime, cel shading), do Tlender: faixas de cor da raiz à ponta, dois brilhos em anel deslocados ao longo do fio e uma borda iluminada.
in Root Color: A cor na raiz.
in Tip Color: A cor na ponta.
in Gradient: Quão rápido a cor passa da raiz para a ponta.
in Bands: Quantas faixas de luz e sombra (cel shading).
in Softness: A suavidade entre as faixas.
in Highlight Color: A cor do brilho principal (o anel).
in Highlight Shift: Desloca o anel ao longo do fio.
in Highlight Width: A largura do anel.
in Secondary Color: A cor do segundo brilho.
in Secondary Shift: Desloca o segundo brilho.
in Secondary Width: A largura do segundo brilho.
in Rim Color: A cor da borda iluminada.
in Rim Strength: A intensidade da borda.
in Rim Width: A largura da borda.
> Só do Tlender: não vai para o .blend.
@example ShaderNodeHairInfo:Random > TlShaderNodeBsdfHairToon:Gradient; TlShaderNodeBsdfHairToon:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeVolumeFire
@tags fogo chama volume fumaca corpo negro
O volume de fogo do Tlender: densidade e cor da fumaça e a chama pela temperatura (corpo negro), lendo as grades de um objeto Volume.
prop Cor do fogo: A paleta da chama: Natural, Quente, Explosão, Azul, Verde ou Roxo.
in Smoke Color: A cor da fumaça.
in Flame Strength: A intensidade da luz da chama.
in Flame Tint: Tinge a chama.
in Temperature Min: A temperatura onde a chama começa (escura).
in Temperature Max: A temperatura da chama mais clara.
in Smoke Glow: O brilho da fumaça quente, perto do fogo.
> Só do Tlender: não vai para o .blend.
in Smoke Shadow: Quanto a fumaça escurece e faz sombra (absorção cinza pela densidade); 0 deixa a fumaça só clara.
in Smoke Ambient: Luz própria da fumaça, na cor dela: mostra a fumaça em cenas escuras.
in Smoke From Heat: Faz o ar quente virar fumaça acima das chamas (a grade de temperatura soma densidade).
@example TlShaderNodeVolumeFire:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeVolumeSmoke
@tags fumaca volume vapor nuvem
O volume de fumaça do Tlender: os mesmos controles do Fogo, ajustados para fumaça sem chama (vapor, chaminé).
prop Cor do fogo: A paleta se a fumaça tiver chama.
in Smoke Color: A cor da fumaça.
in Flame Strength: A intensidade da chama (0 na fumaça).
in Flame Tint: Tinge a chama.
in Temperature Min: A temperatura onde a chama começa.
in Temperature Max: A temperatura da chama mais clara.
in Smoke Glow: O brilho da fumaça quente.
> Só do Tlender: não vai para o .blend.
in Smoke Shadow: Quanto a fumaça escurece e faz sombra (absorção cinza pela densidade); 0 deixa a fumaça só clara.
in Smoke Ambient: Luz própria da fumaça, na cor dela: mostra a fumaça em cenas escuras.
in Smoke From Heat: Faz o ar quente virar fumaça (a grade de temperatura soma densidade).
@example TlShaderNodeVolumeSmoke:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeVolumeExplosion
@tags explosao volume fogo fumaca
O volume de explosão do Tlender: fumaça escura e densa e uma chama forte e quente.
prop Cor do fogo: A paleta da chama (padrão Explosão).
in Smoke Color: A cor da fumaça.
in Flame Strength: A intensidade da chama.
in Flame Tint: Tinge a chama.
in Temperature Min: A temperatura onde a chama começa.
in Temperature Max: A temperatura da chama mais clara.
in Smoke Glow: O brilho da fumaça quente.
> Só do Tlender: não vai para o .blend.
in Smoke Shadow: Quanto a fumaça escurece e faz sombra (absorção cinza pela densidade); 0 deixa a fumaça só clara.
in Smoke Ambient: Luz própria da fumaça, na cor dela: mostra a fumaça em cenas escuras.
in Smoke From Heat: Faz o ar quente virar fumaça acima da bola de fogo (a grade de temperatura soma densidade).
@example TlShaderNodeVolumeExplosion:Volume > ShaderNodeOutputMaterial:Volume

# ---------------------------------------------------------------- Shader: Textura

@node ShaderNodeTexImage
@tags textura de imagem png jpg exr foto mapa udim video
Lê uma imagem (PNG, JPEG, EXR, HDR, vídeo, sequência ou UDIM) pelas coordenadas, em geral o mapa UV.
prop Interpolação: Linear (suave entre os pixels) ou Mais próximo (pixels duros, para pixel art).
prop Extensão: Fora do quadrado 0–1: Repetir (ladrilha), Estender (repete a borda), Recortar (transparente) ou Espelhar.
prop Modo do alfa: Como o alfa do arquivo é tratado: Direto, Pré-multiplicado, Canais empacotados (o alfa é um dado) ou Nenhum.
in Vector: As coordenadas da imagem; sem ligação, o mapa UV.
out Color: A cor do pixel.
out Alpha: O alfa do pixel.
- O campo da imagem tem a seta com as imagens da cena, Nova e Abrir.
- Mapas de normal, rugosidade e máscaras: espaço de cor Non-Color.
@example ShaderNodeTexCoord:UV > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexImage:Vector; ShaderNodeTexImage:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexEnvironment
@tags ambiente hdri mundo ceu panorama equirretangular
Lê uma imagem panorâmica (HDRI) pela direção: o céu e a luz do Mundo.
prop Interpolação: Linear, Mais próximo, Cúbica ou Inteligente (as duas últimas leem como Linear).
prop Projeção: Equirretangular (latitude-longitude, o comum) ou Bola espelhada.
in Vector: A direção; sem ligação, a do raio que saiu da cena. Gire o céu com um Mapeamento.
out Color: A cor na direção.
out Alpha: O alfa na direção.
@example ShaderNodeTexEnvironment:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node ShaderNodeTexNoise
@tags ruido perlin fbm nuvens sujeira procedural
Ruído Perlin fractal: variação suave e orgânica para sujeira, nuvens, rugosidade e para deformar outras texturas.
prop Normalizar: Mantém o resultado entre 0 e 1 com qualquer Detalhe.
in Detail: Quantas oitavas: 0 é um ruído liso, 15 tem detalhe fino.
in Roughness: Quanto cada oitava fina pesa: maior deixa o ruído mais granulado.
in Lacunarity: Quanto a escala cresce de uma oitava para a próxima.
in Distortion: Deforma o ruído com outro ruído (aspecto de líquido, mármore).
out Fac: O ruído em cinza.
out Color: Ruído independente em cada canal (cor).
prop Dimensões: Em quantas dimensões o ruído é lido: 1D (só o W), 2D (X e Y), 3D (o padrão) ou 4D (o vetor e o W).
in W: A quarta coordenada (1D e 4D): animar o W faz o ruído mudar no lugar, sem andar pela superfície.
in Offset: Desloca o nível das cristas nos tipos Multifractal híbrido, Cristas e Terreno heterogêneo.
in Gain: O ganho das oitavas no Multifractal híbrido e nas Cristas: maior deixa o detalhe fino mais forte.
@example ShaderNodeTexNoise:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexVoronoi
@tags voronoi celulas worley pedras escamas
Células de Voronoi (Worley): a distância à célula mais próxima, com cor e posição por célula. Pedras, escamas, rachaduras, bolhas.
prop Característica: F1 (a célula mais próxima) ou F2 (a segunda mais próxima: bordas entre células).
prop Métrica: Como a distância é medida: Euclidiana (redonda), Manhattan (losangos) ou Chebychev (quadrados).
out Distance: A distância ao ponto da célula: 0 no centro.
out Color: Uma cor aleatória por célula.
out Position: A posição do ponto da célula.
@example ShaderNodeTexVoronoi:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexChecker
@tags xadrez quadriculado tabuleiro teste
Um xadrez de duas cores, para testar UVs e escalas.
in Color1: A cor de uma das casas.
in Color2: A cor da outra casa.
out Color: A cor do xadrez.
out Fac: 1 numa casa, 0 na outra (uma máscara).
@example ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexGradient
@tags gradiente degrade rampa radial esferico
Um gradiente que vai de 0 a 1 ao longo das coordenadas (linear, radial, esférico...), para degradês e máscaras.
prop Tipo: A forma: Linear, Quadrático, Suavizado, Diagonal, Esférico, Esfera quadrática ou Radial.
out Color: O gradiente em cinza.
out Fac: O gradiente (0 a 1).
@example ShaderNodeTexGradient:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexWave
@tags ondas faixas aneis madeira listras
Faixas ou anéis senoidais, com distorção por ruído: madeira, listras, ondas.
prop Tipo: Faixas (retas) ou Anéis (círculos).
prop Direção: O eixo das faixas ou anéis.
prop Perfil: A forma da onda: Seno, Serra ou Triângulo.
in Detail Scale: A escala do ruído da distorção.
in Detail Roughness: A rugosidade do ruído da distorção.
in Phase Offset: Desloca as ondas (anime para que andem).
out Color: As ondas em cinza.
out Fac: As ondas (0 a 1).
@example ShaderNodeTexWave:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexWhiteNoise
@tags ruido branco aleatorio por face
Um número aleatório por ponto de entrada, sem continuidade: com coordenadas por célula ou por objeto vira uma cor aleatória por elemento.
out Value: Um número de 0 a 1.
out Color: Uma cor aleatória.
@example ShaderNodeObjectInfo:Location > ShaderNodeTexWhiteNoise:Vector; ShaderNodeTexWhiteNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexBrick
@tags tijolos parede alvenaria argamassa
Tijolos com argamassa e fileiras deslocadas, como o do Blender.
prop Frequência do deslocamento: A cada quantas fileiras o deslocamento se repete.
prop Frequência do achatamento: A cada quantas fileiras o achatamento se repete.
in Color1: Uma cor dos tijolos.
in Color2: A outra cor (cada tijolo fica entre as duas).
in Mortar: A cor da argamassa.
in Mortar Size: A largura da argamassa.
in Mortar Smooth: Suaviza a borda entre tijolo e argamassa.
in Bias: Puxa a cor dos tijolos para a Cor 1 (negativo) ou a Cor 2 (positivo).
in Brick Width: A largura do tijolo.
in Row Height: A altura da fileira.
in Offset: O deslocamento das fileiras (0,5 = meio tijolo).
in Squash: Achata os tijolos das fileiras escolhidas pela frequência.
out Color: A cor dos tijolos e da argamassa.
out Fac: 1 na argamassa, 0 nos tijolos (uma máscara).
@example ShaderNodeTexBrick:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexMagic
@tags magica psicodelica interferencia
Um padrão psicodélico de interferência (o Magic do Blender): tecidos estampados, efeitos abstratos.
prop Profundidade: Quantas iterações: mais dá um padrão mais complexo.
out Color: A cor do padrão.
out Fac: O padrão em cinza.
@example ShaderNodeTexMagic:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexWeave
@tags trama tecido fios urdidura sarja cetim tafeta
A trama de um tecido (do Tlender): fios redondos que sobem e descem, com fibras torcidas e cor por fio.
prop Padrão da trama: Tafetá (um sobre um), Sarja (diagonal, jeans), Cetim (fios longos, brilho) ou Cesta.
in Scale: Quantos fios por unidade de UV.
in Thread Width: A largura do fio (o resto é vão).
in Warp Color: A cor dos fios da urdidura (no comprimento).
in Weft Color: A cor dos fios da trama (na largura).
in Fibers: As fibras torcidas dentro do fio.
in Randomness: A variação de cor e altura entre os fios.
out Color: A cor dos fios.
out Height: A altura (para um Relevo).
out Warp: 1 onde a urdidura está por cima, 0 onde é a trama.
@example TlShaderNodeTexWeave:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeTexWeave:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexCracks
@tags rachaduras lama seca terra gelo craquelado
Rachaduras entre placas (do Tlender): Voronoi com a distância exata à borda e um segundo nível de rachaduras finas.
in Width: A largura das rachaduras.
in Detail: Quanto das rachaduras finas aparece dentro das placas.
in Curl: Quanto as placas se curvam nas bordas (lama seca).
out Fac: 1 nas rachaduras, 0 nas placas.
out Height: A altura das placas (para um Relevo).
out Random: Um número por placa.
out Distance: A distância à rachadura mais próxima.
@example TlShaderNodeTexCracks:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexStones
@tags pedras calcada cascalho seixos argamassa
Pedras arredondadas com argamassa entre elas (do Tlender): calçadas, muros de pedra, cascalho.
in Mortar Size: A largura da argamassa.
in Roundness: O arredondamento das pedras.
out Fac: 1 na argamassa, 0 nas pedras.
out Height: A altura (pedras abauladas).
out Random: Um número por pedra.
out Color: Uma cor por pedra.
@example TlShaderNodeTexStones:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexGrains
@tags graos areia neve brilho faiscas
Grãos (do Tlender): areia, neve, açúcar. A Faceta inclina a normal de cada grão para faíscas que piscam.
in Grain Size: O tamanho do grão dentro da sua célula.
out Height: A altura dos grãos.
out Random: Um número por grão.
out Facet: Um vetor por grão (de -1 a 1): incline uma normal com ele para cintilação.
out Gap: 1 nos vãos entre os grãos.
@example TlShaderNodeTexGrains:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexOcean
@tags oceano ondas mar agua gerstner espuma
Ondas de oceano (do Tlender): soma de ondas direcionais de crista aguda, com espuma nas cristas.
prop Repetível: Ajusta as ondas para que a textura repita a cada 1 / Escala (ladrilhos sem emenda).
in Direction: A direção principal das ondas.
in Spread: Quanto as ondas se espalham em volta da direção.
in Choppiness: Quão aguda é a crista.
in Waves: Quantas ondas são somadas (1 a 16).
in Time: O tempo: anime para que o mar ande.
out Height: A altura da água (para um Relevo).
out Foam: A espuma nas cristas.
@example TlShaderNodeTexOcean:Height > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfGlass:Normal; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexFibers
@tags fibras madeira veios casca cabelo
Fibras esticadas num eixo (do Tlender): veios de madeira, casca, tecidos grossos.
in Stretch: Quanto as fibras se esticam ao longo do eixo.
in Roughness: Quanto as oitavas finas pesam.
out Fac: As fibras.
out Ridges: Cristas finas entre as fibras.
@example TlShaderNodeTexFibers:Fac > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: materiais de simulação (Tlender)

@node TlShaderNodeWater
@tags agua mar lago oceano espuma ondas volume
Água realista (do Tlender): vidro com o IOR da água, ondas e marolas no relevo, espuma nas cristas e absorção pela profundidade.
in Color: A cor que a água tinge pela profundidade.
in Density: Quão rápido a cor aparece com a profundidade.
in Wave Scale: A escala das ondas.
in Wave Height: A altura das ondas no relevo.
in Ripples: As marolas finas por cima.
in Wave Direction: A direção das ondas.
in Foam: Quanto das cristas fica com espuma.
in Foam Color: A cor da espuma.
in Foam Mask: Uma máscara de espuma (ligue o atributo foam de um líquido).
out Volume: A absorção para a entrada Volume da Saída (sem ela, o vidro tinge pelo comprimento do raio).
@example TlShaderNodeWater:BSDF > ShaderNodeOutputMaterial:Surface; TlShaderNodeWater:Volume > ShaderNodeOutputMaterial:Volume

@node TlShaderNodeWaterToon
@tags agua estilizada toon cartoon faixas espuma
Água estilizada (do Tlender): faixas da cor rasa à funda pelo ângulo, brilho de Fresnel e espuma de células.
in Shallow Color: A cor da água vista de lado (rasa).
in Deep Color: A cor da água vista de cima (funda).
in Bands: Quantas faixas de cor.
in Highlight: O brilho nas bordas.
in Foam Color: A cor da espuma.
in Foam: Quanta espuma.
in Foam Scale: O tamanho das manchas de espuma.
in Foam Mask: Uma máscara de espuma (um atributo).
@example TlShaderNodeWaterToon:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeFabric
@tags tecido algodao jeans seda veludo la roupa
Tecido (do Tlender): a trama no relevo, a penugem nas bordas e translucidez, com predefinições por tipo.
prop Tipo: Algodão, Jeans, Seda, Veludo ou Lã: muda o padrão da trama, o brilho e a penugem.
in Color: A cor principal do tecido.
in Secondary Color: A cor dos fios da trama (no jeans, os fios brancos).
in Weave Scale: A escala da trama em UV.
in Weave Strength: A força do relevo da trama.
in Fuzz: A penugem (brilho aveludado nas bordas).
in Translucency: Quanto de luz atravessa.
@example TlShaderNodeFabric:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSoil
@tags terra solo chao pedrinhas
Terra (do Tlender): duas cores misturadas por ruído, pedrinhas e umidade.
in Color 2: A segunda cor da terra.
in Pebbles: Quanto do chão tem pedrinhas.
in Pebble Scale: O tamanho das pedrinhas.
in Pebble Color: A cor das pedrinhas.
@example ShaderNodeAttribute:Fac > TlShaderNodeSoil:Wetness; TlShaderNodeSoil:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeMud
@tags lama barro pocas rachaduras
Lama (do Tlender): molhada com poças onde há umidade e rachada onde seca.
in Puddles: Quanto do chão vira poça.
in Puddle Scale: O tamanho das poças.
in Cracks: As rachaduras que aparecem conforme a lama seca.
in Crack Scale: O tamanho das placas rachadas.
@example ShaderNodeAttribute:Fac > TlShaderNodeMud:Wetness; TlShaderNodeMud:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSand
@tags areia praia deserto dunas cintilacao
Areia (do Tlender): grãos com cintilação, ondulações de vento e umidade.
in Color Variation: A variação de cor entre os grãos.
in Grain Scale: O tamanho dos grãos.
in Sparkle: Quantos grãos cintilam.
in Ripples: A força das ondulações de vento.
in Ripple Scale: O tamanho das ondulações.
in Ripple Direction: A direção das ondulações.
@example TlShaderNodeSand:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSnow
@tags neve gelo branco cintilacao
Neve (do Tlender): branca com subsuperfície, grãos que cintilam e relevo suave.
in Subsurface: Quanto a luz entra na neve.
in Subsurface Scale: Até onde a luz anda dentro da neve.
in Sparkle: Quantos grãos cintilam.
in Grain Scale: O tamanho dos grãos.
@example TlShaderNodeSnow:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeIce
@tags gelo congelado geada rachaduras
Gelo (do Tlender): vidro com o IOR do gelo, geada fosca e rachaduras internas.
in Frost: A geada (camada fosca e branca).
in Cracks: As rachaduras no gelo.
@example TlShaderNodeIce:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeRock
@tags rocha pedra estratos rachaduras
Rocha (do Tlender): duas cores, estratos (camadas), rachaduras e relevo forte.
in Color 2: A segunda cor da rocha.
in Strata: As camadas horizontais.
in Cracks: As rachaduras.
@example TlShaderNodeRock:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBark
@tags casca de arvore tronco madeira
Casca de árvore (do Tlender): fibras esticadas ao longo do eixo com rachaduras fundas.
prop Eixo: O eixo do tronco (as fibras correm ao longo dele).
in Color 2: A segunda cor da casca.
in Stretch: Quanto as fibras se esticam.
in Cracks: A profundidade das rachaduras.
@example TlShaderNodeBark:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLeaf
@tags folha vegetacao nervuras translucido
Folha (do Tlender): translucidez colorida, nervuras pela UV e brilho ceroso.
in Translucent Color: A cor da luz que atravessa a folha.
in Translucency: Quanto de luz atravessa.
in Veins: A força das nervuras.
in Vein Scale: Quantas nervuras.
in Vector: As coordenadas das nervuras (sem ligação, o mapa UV: a folha deve ter a UV da forma).
@example TlShaderNodeLeaf:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeLava
@tags lava magma vulcao emissao
Lava (do Tlender): crosta escura rachada com o magma brilhando nas rachaduras (corpo negro). É uma luz na cena.
in Crust Color: A cor da crosta fria.
in Temperature: A temperatura do magma (cor do corpo negro).
in Heat: Quanto da superfície está derretida.
in Strength: A intensidade da luz do magma.
in Crack Width: A largura das rachaduras.
in Flow: O tempo do fluxo: anime para que a lava se mova.
@example TlShaderNodeLava:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Cor

@node ShaderNodeMix
@tags misturar mix cor vetor float multiplicar tela sobrepor
Mistura dois valores (números, vetores ou cores) pelo fator, com os modos de mistura de cor (Multiplicar, Tela, Sobrepor...).
prop Tipo de dado: O que é misturado: Float, Vetor ou Cor (mostra as entradas desse tipo).
prop Modo: O modo de mistura das cores (Mistura, Adicionar, Multiplicar, Tela, Sobrepor...).
prop Limitar fator: Prende o fator entre 0 e 1.
prop Limitar resultado: Prende a cor resultante entre 0 e 1.
in Factor: Quanto de B entra: 0 só A, 1 só B (pelo modo).
in A_Float: O primeiro número.
in B_Float: O segundo número.
in A_Vector: O primeiro vetor.
in B_Vector: O segundo vetor.
in A_Color: A cor de baixo.
in B_Color: A cor de cima (aplicada pelo modo).
out Result_Float: O número misturado.
out Result_Vector: O vetor misturado.
out Result_Color: A cor misturada.
- No Compositor, mistura imagens pixel a pixel.
@example ShaderNodeTexNoise:Fac > ShaderNodeMix:Factor; ShaderNodeMix:Result_Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeInvert
@tags inverter negativo cor
Inverte a cor (1 − cor), misturado pelo fator.
in Color: A cor a inverter.
out Color: A cor invertida.
@example ShaderNodeTexNoise:Color > ShaderNodeInvert:Color; ShaderNodeInvert:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeHueSaturation
@tags matiz saturacao valor hsv
Ajusta a matiz, a saturação e o valor de uma cor.
in Hue: Gira a matiz: 0,5 não muda; 0 e 1 dão a volta inteira.
in Saturation: Multiplica a saturação: 1 não muda, 0 cinza.
in Value: Multiplica o brilho: 1 não muda.
in Color: A cor a ajustar.
out Color: A cor ajustada.
@example ShaderNodeTexChecker:Color > ShaderNodeHueSaturation:Color; ShaderNodeHueSaturation:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBrightContrast
@tags brilho contraste
Ajusta o brilho (soma) e o contraste (afasta do cinza médio).
in Color: A cor a ajustar.
in Bright: Soma ao brilho.
in Contrast: Aumenta (positivo) ou diminui o contraste.
out Color: A cor ajustada.
@example ShaderNodeTexNoise:Color > ShaderNodeBrightContrast:Color; ShaderNodeBrightContrast:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeGamma
@tags gama potencia curva
Eleva a cor a uma potência (gama): valores maiores que 1 escurecem os tons médios.
in Color: A cor.
in Gamma: O expoente.
out Color: A cor com o gama.
@example ShaderNodeTexGradient:Color > ShaderNodeGamma:Color; ShaderNodeGamma:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGBCurve
@tags curvas rgb ajuste de cor tonalidade
Curvas de cor por canal (como num editor de fotos): uma curva combinada e uma para cada canal R, G e B.
prop Extensão: Fora dos pontos: Estender horizontal (mantém o valor da ponta) ou Estender extrapolado (continua a inclinação).
in Color: A cor a ajustar.
out Color: A cor pelas curvas.
@example ShaderNodeTexNoise:Color > ShaderNodeRGBCurve:Color; ShaderNodeRGBCurve:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetness
@tags molhado umidade chuva agua escurecer
Molha um material (do Tlender): escurece a cor e a deixa saturada, alisa a rugosidade e liga um verniz de água conforme a umidade.
in Color: A cor seca do material.
in Roughness: A rugosidade seca.
in Wetness: A umidade (0 seco, 1 encharcado): ligue o atributo wetness.
in Porosity: Quanto o material absorve água (poroso escurece mais).
out Color: A cor molhada.
out Roughness: A rugosidade molhada.
out Coat: O peso do verniz de água (ligue no Peso do revestimento).
@example TlShaderNodeWetness:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetness:Roughness > ShaderNodeBsdfPrincipled:Roughness; TlShaderNodeWetness:Coat > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Vetor

@node ShaderNodeMapping
@tags mapeamento mover girar escalar coordenadas textura
Move, gira e escala coordenadas: posicione e repita uma textura.
prop Tipo: Ponto (move, gira e escala), Textura (o inverso: move a textura), Vetor (sem mover) ou Normal.
in Vector: As coordenadas de entrada (de uma Coordenadas de textura).
in Location: O deslocamento.
in Rotation: A rotação em graus em cada eixo.
in Scale: A escala em cada eixo: 2 repete a textura 2 vezes.
out Vector: As coordenadas transformadas: ligue no Vetor de uma textura.
@example ShaderNodeTexCoord:Generated > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexChecker:Vector; ShaderNodeTexChecker:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBump
@tags relevo bump altura normal detalhe
Transforma uma altura (textura em cinza) numa normal com relevo, sem mudar a geometria.
prop Inverter: Inverte o relevo (o que subia afunda).
in Strength: A força do relevo.
in Distance: A escala da altura em unidades do mundo.
in Height: A altura (uma textura em cinza).
in Filter Width: A distância das amostras em pixels (Blender 4.1+).
out Normal: A normal com relevo: ligue na Normal de um shader.
@example ShaderNodeTexNoise:Fac > ShaderNodeBump:Height; ShaderNodeBump:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeNormalMap
@tags mapa normal normal map textura azul tangente directx opengl
Converte a cor de uma textura de normal (azulada) numa normal de sombreamento.
prop Espaço: Espaço tangente (o comum, segue a UV), do objeto, do mundo ou os do Blender.
prop Convenção: OpenGL (verde para cima, a do Blender) ou DirectX (verde para baixo, Unreal/Substance).
in Strength: A força do relevo.
in Color: A cor da textura de normal (imagem em Non-Color).
@example ShaderNodeTexImage:Color > ShaderNodeNormalMap:Color; ShaderNodeNormalMap:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeDisplacement
@tags deslocamento altura displacement
Desloca a superfície pela altura ao longo da normal. No Tlender (como o "Só relevo" do Blender) vira a normal de sombreamento do material inteiro.
prop Espaço: Do objeto (segue a escala do objeto) ou do mundo.
in Height: A altura (uma textura).
in Midlevel: A altura que não desloca (0,5 para texturas de 0 a 1).
in Scale: Multiplica o deslocamento.
out Displacement: O deslocamento: ligue no Deslocamento da Saída do material.
@example ShaderNodeTexNoise:Fac > ShaderNodeDisplacement:Height; ShaderNodeDisplacement:Displacement > ShaderNodeOutputMaterial:Displacement; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorDisplacement
@tags deslocamento vetorial vector displacement
Desloca por um vetor (uma textura de deslocamento vetorial), em espaço tangente, do objeto ou do mundo.
prop Espaço: O espaço do vetor da textura.
in Vector: O vetor de deslocamento (uma imagem).
in Midlevel: O valor que não desloca.
in Scale: Multiplica o deslocamento.
out Displacement: O deslocamento: ligue no Deslocamento da Saída do material.
@example ShaderNodeTexImage:Color > ShaderNodeVectorDisplacement:Vector; ShaderNodeVectorDisplacement:Displacement > ShaderNodeOutputMaterial:Displacement

@node ShaderNodeNormal
@tags normal direcao produto escalar
Uma direção escolhida no node e o produto escalar dela com a normal de entrada (luz falsa, máscaras por direção).
in Normal: A normal comparada com a direção.
out Normal: A direção escolhida.
out Dot: O produto escalar: 1 quando a normal aponta para a direção, −1 ao contrário.
@example ShaderNodeNormal:Dot > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorRotate
@tags rotacao vetorial girar vetor
Gira um vetor em volta de um centro: por eixo e ângulo, por um eixo X/Y/Z ou por Euler.
prop Tipo: Eixo e ângulo, Eixo X, Eixo Y, Eixo Z ou Euler XYZ.
prop Inverter: Gira no sentido contrário.
in Vector: O vetor a girar.
in Center: O ponto em volta do qual gira.
in Axis: O eixo (no tipo Eixo e ângulo).
in Angle: O ângulo.
in Rotation: As rotações em X, Y e Z (no tipo Euler).
out Vector: O vetor girado.
@example ShaderNodeTexCoord:Object > ShaderNodeVectorRotate:Vector; ShaderNodeVectorRotate:Vector > ShaderNodeTexWave:Vector; ShaderNodeTexWave:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorCurve
@tags curvas vetoriais curva por eixo
Passa cada componente de um vetor por uma curva (X, Y e Z).
prop Extensão: Fora dos pontos: Estender horizontal ou Estender extrapolado.
in Vector: O vetor.
out Vector: O vetor pelas curvas.
@example ShaderNodeTexCoord:Generated > ShaderNodeVectorCurve:Vector; ShaderNodeVectorCurve:Vector > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Conversor

@node ShaderNodeValToRGB
@tags rampa de cor color ramp gradiente mapa de cores
Transforma um número de 0 a 1 numa cor por uma rampa de paradas editáveis: colore máscaras e ruídos.
prop Interpolação: Entre as paradas: Linear, Suave, Constante (faixas duras), B-Spline ou Cardinal.
in Fac: A posição na rampa (0 a 1).
out Color: A cor da rampa nessa posição.
out Alpha: O alfa da rampa nessa posição.
- Clique na faixa para escolher uma parada; arraste para mover; Ctrl+clique adiciona.
@example ShaderNodeTexVoronoi:Distance > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMath
@tags matematica somar multiplicar potencia seno minimo maximo comparar
Uma operação matemática em números (somar, multiplicar, potência, seno, mínimo, comparar...): o canivete dos materiais.
prop Operação: A operação; algumas usam só o primeiro valor, outras o terceiro (Multiplicar e somar, Comparar, Encaixar...).
prop Limitar: Prende o resultado entre 0 e 1.
in Value: O primeiro valor.
in Value_001: O segundo valor.
in Value_002: O terceiro valor (só em algumas operações).
out Value: O resultado.
- No Compositor, calcula em cada pixel.
@example ShaderNodeTexNoise:Fac > ShaderNodeMath:Value; ShaderNodeMath:Value > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeVectorMath
@tags matematica vetorial produto vetorial normalizar distancia
Uma operação em vetores (somar, produto escalar e vetorial, normalizar, distância, refletir...).
prop Operação: A operação; as que dão um número (comprimento, distância, produto escalar) saem em Valor.
in Vector: O primeiro vetor.
in Vector_001: O segundo vetor.
in Vector_002: O terceiro vetor (Multiplicar e somar, Encaixar...).
in Scale: O escalar (na operação Escalar).
out Vector: O vetor resultante.
out Value: O número resultante (comprimento, distância, produto escalar).
@example ShaderNodeTexCoord:Object > ShaderNodeVectorMath:Vector; ShaderNodeVectorMath:Value > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeMapRange
@tags mapear intervalo remapear normalizar degraus smoothstep
Leva um valor de um intervalo para outro (De mín./máx. para Para mín./máx.), com interpolação linear, em degraus ou suave.
prop Interpolação: Linear, Em degraus (por Degraus), Smooth step ou Smoother step.
prop Limitar: Prende o resultado no intervalo de saída.
in Value: O valor de entrada.
in From Min: O início do intervalo de entrada.
in From Max: O fim do intervalo de entrada.
in To Min: O valor de saída no início.
in To Max: O valor de saída no fim.
in Steps: Quantos degraus (na interpolação Em degraus).
out Result: O valor remapeado.
@example ShaderNodeTexNoise:Fac > ShaderNodeMapRange:Value; ShaderNodeMapRange:Result > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeClamp
@tags limitar clamp prender minimo maximo
Prende um valor entre um mínimo e um máximo.
prop Tipo: Mín Máx (prende) ou Intervalo (aceita mínimo maior que o máximo, trocando os dois).
in Value: O valor.
in Min: O mínimo.
in Max: O máximo.
out Result: O valor preso.
@example ShaderNodeTexNoise:Fac > ShaderNodeClamp:Value; ShaderNodeClamp:Result > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSeparateXYZ
@tags separar xyz componentes
Separa um vetor em X, Y e Z.
in Vector: O vetor.
out X: A componente X.
out Y: A componente Y.
out Z: A componente Z.
@example ShaderNodeTexCoord:Generated > ShaderNodeSeparateXYZ:Vector; ShaderNodeSeparateXYZ:Z > ShaderNodeValToRGB:Fac; ShaderNodeValToRGB:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeCombineXYZ
@tags combinar xyz vetor
Junta três números num vetor.
out Vector: O vetor (X, Y, Z).
@example ShaderNodeValue:Value > ShaderNodeCombineXYZ:X; ShaderNodeCombineXYZ:Vector > ShaderNodeTexNoise:Vector; ShaderNodeTexNoise:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSeparateColor
@tags separar cor canais rgb hsv hsl
Separa uma cor em três canais: RGB, HSV ou HSL.
prop Modo: RGB (vermelho, verde, azul), HSV (matiz, saturação, valor) ou HSL.
in Color: A cor.
out Red: O 1º canal (vermelho; matiz em HSV/HSL).
out Green: O 2º canal (verde; saturação).
out Blue: O 3º canal (azul; valor ou luminosidade).
- Use com texturas empacotadas (ORM: oclusão, rugosidade e metálico em R, G e B).
@example ShaderNodeTexImage:Color > ShaderNodeSeparateColor:Color; ShaderNodeSeparateColor:Green > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeSeparateColor:Blue > ShaderNodeBsdfPrincipled:Metallic; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeCombineColor
@tags combinar cor canais rgb hsv
Junta três canais numa cor (RGB, HSV ou HSL).
prop Modo: RGB, HSV ou HSL.
in Red: O 1º canal (vermelho; matiz em HSV/HSL).
in Green: O 2º canal (verde; saturação).
in Blue: O 3º canal (azul; valor ou luminosidade).
out Color: A cor.
@example ShaderNodeTexNoise:Fac > ShaderNodeCombineColor:Red; ShaderNodeCombineColor:Color > ShaderNodeBsdfPrincipled:Base Color; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeRGBToBW
@tags rgb para preto e branco cinza luminancia
Converte uma cor em cinza pela luminância.
in Color: A cor.
out Val: O cinza (a luminância).
@example ShaderNodeTexImage:Color > ShaderNodeRGBToBW:Color; ShaderNodeRGBToBW:Val > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeBlackbody
@tags corpo negro temperatura kelvin luz fogo
A cor da luz de um corpo negro pela temperatura em Kelvin: 1500 vela, 3000 lâmpada quente, 6500 luz do dia.
out Color: A cor (com luminância 1).
@example ShaderNodeBlackbody:Color > ShaderNodeEmission:Color; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeFloatCurve
@tags curva de valor curva float
Passa um número por uma curva editável.
prop Extensão: Fora dos pontos: Estender horizontal ou Estender extrapolado.
in Factor: Quanto da curva é aplicado.
in Value: O valor de entrada.
out Value: O valor pela curva.
@example ShaderNodeTexNoise:Fac > ShaderNodeFloatCurve:Value; ShaderNodeFloatCurve:Value > ShaderNodeBsdfPrincipled:Roughness; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

# ---------------------------------------------------------------- Shader: Saída e Mundo

@node ShaderNodeOutputMaterial
@tags saida do material output superficie volume deslocamento
O fim da árvore do material: o que chega aqui é o que se renderiza.
in Surface: O shader da superfície.
in Volume: O shader do volume dentro da malha (fumaça, absorção do vidro colorido).
in Displacement: O deslocamento (vira relevo de sombreamento no Tlender).
in Thickness: A espessura do objeto (do EEVEE; guardada para o .blend).
@example ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node ShaderNodeSubsurfaceScattering
@tags subsuperficie sss pele cera marmore leite jade bssrdf
Espalhamento subsuperficial sozinho: a luz entra na superfície, anda por dentro e sai em outro ponto (pele, cera, mármore, leite). O Principled faz o mesmo pelo Peso da subsuperfície.
prop Método: Random Walk (o padrão: segue a luz dentro da malha), Random Walk (Skin) (para pele) ou Christensen-Burley (espalhamento mais curto e suave).
in Color: A cor do material depois do espalhamento.
in Scale: Multiplica o Raio: o tamanho do espalhamento em metros.
in Radius: Até onde a luz anda por dentro em cada canal (R, G, B): na pele o vermelho vai mais longe.
in IOR: O índice de refração na entrada da luz (só no Random Walk (Skin)).
in Roughness: A rugosidade da superfície por onde a luz entra.
in Anisotropy: A direção do espalhamento dentro do material: positivo segue para a frente.
out BSSRDF: O shader de subsuperfície: ligue à Superfície da Saída do material ou a um Misturar shader.
- A malha precisa ser fechada e ter espessura; o raio é em metros, então a escala do objeto importa.
@example ShaderNodeSubsurfaceScattering:BSSRDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetLayer
@tags molhado agua chuva camada umidade
Camada molhada (do Tlender): põe uma versão molhada do material por cima onde há umidade. É o que o modificador Camada molhada liga na saída do material.
in Shader: O material seco.
in Wet Shader: Um material próprio para a parte molhada; sem ligação, o seco escurecido e liso.
in Wetness: A umidade (0 seco, 1 encharcado); sem ligação, o atributo "wetness" da malha.
in Strength: O quanto a camada vale.
in Darken: Quanto a cor escurece molhada.
in Roughness: A rugosidade da água por cima.
in Tint: Tinge a parte molhada.
in Edge: A largura da passagem suave entre o seco e o molhado.
in Noise: Quanto um ruído quebra essa borda.
in Noise Scale: A escala desse ruído.
in Vector: As coordenadas do ruído (sem ligação, as do objeto).
out Shader: O material com a camada: ligue à Superfície da Saída do material.
> Só do Tlender: não vai para o .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeWetLayer:Shader; TlShaderNodeWetLayer:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBurnLayer
@tags queimado queimar fogo carvao brasa papel
Queimado (do Tlender): carvão, borda chamuscada, brasa que brilha e, no modo Consumir, o furo transparente, por cima do material. É o que o modificador Queimar liga na saída do material.
in Shader: O material antes de queimar.
in Char: Quanto o ponto virou carvão (sem ligação, o atributo "char").
in Ember: A brasa, a parte que brilha (sem ligação, o atributo "ember").
in Burn: Quanto foi consumido: 1 vira um furo transparente (sem ligação, o atributo "burn").
in Char Color: A cor do carvão.
in Scorch Color: A cor da borda chamuscada, antes do carvão.
in Char Roughness: A rugosidade do carvão.
in Ember Temperature: A temperatura da brasa em Kelvin (a cor vem do corpo negro).
in Ember Strength: A intensidade da luz da brasa.
in Edge Noise: Quanto um ruído quebra a borda da queima.
in Noise Scale: A escala desse ruído.
in Vector: As coordenadas do ruído (sem ligação, as do objeto).
out Shader: O material queimado: ligue à Superfície da Saída do material.
> Só do Tlender: não vai para o .blend.
@example TlShaderNodeBurnInfo:Char > TlShaderNodeBurnLayer:Char; ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeBurnLayer:Shader; TlShaderNodeBurnLayer:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeBurnInfo
@tags queimado queimar carvao brasa umidade atributos
Os atributos que o modificador Queimar grava na malha, para montar o seu próprio material de queima.
out Char: Quanto o ponto virou carvão (0 a 1).
out Ember: A brasa: quanto o ponto ainda brilha (0 a 1).
out Burn: Quanto o ponto foi consumido (0 a 1).
out Temperature: A temperatura do ponto em Kelvin.
out Wetness: A umidade do ponto (atributo "wetness"), do líquido ou da camada molhada.
> Só do Tlender.
@example TlShaderNodeBurnInfo:Ember > ShaderNodeEmission:Strength; ShaderNodeEmission:Emission > ShaderNodeOutputMaterial:Surface

@node ShaderNodeTexSky
@tags ceu sol atmosfera mundo azul nishita
O céu do Blender: a cor do céu pela atmosfera (Rayleigh, Mie e ozônio) com o disco do sol, para o Fundo do Mundo.
prop Tipo do céu: Espalhamento único ou múltiplo (o padrão do Blender 5); Preetham e Hosek / Wilkie viram o múltiplo.
in Sun Disc: Mostra o disco do sol no céu.
in Sun Size: O diâmetro angular do sol.
in Sun Intensity: Multiplica o brilho do sol.
in Sun Elevation: A altura do sol acima do horizonte (abaixo de 0: noite).
in Sun Rotation: A direção do sol em volta do eixo Z.
in Altitude: A altitude de quem olha, em metros.
in Air: A densidade do ar (Rayleigh): o azul do céu.
in Aerosol Density: A densidade de poeira e névoa (Mie): o halo em volta do sol.
in Ozone: A densidade do ozônio: o azul do céu no crepúsculo.
in Turbidity: A turvação do ar (só nos modelos antigos).
in Ground Albedo: A cor refletida pelo chão (só nos modelos antigos).
out Color: A cor do céu na direção do raio: ligue à Cor do Fundo.
- O brilho é físico: com o sol alto, baixe a exposição da cena.
@example ShaderNodeTexSky:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node TlShaderNodeSky
@tags ceu sol lua estrelas nuvens dia noite hora mundo
O céu completo do Tlender: atmosfera, sol, lua, estrelas e nuvens volumétricas, com a hora do dia e o vento. As predefinições ficam na aba Mundo > Céu.
prop Espalhamento: Único ou Múltiplo (mais luz no céu e no horizonte).
prop Posição do sol: Manual (Elevação e Rotação), Hora do dia (pela hora, o dia do ano e a latitude) ou Objeto (segue uma luz Sol da cena).
prop Qualidade das nuvens: De Baixa a Ultra: mais passos nas nuvens e mais tempo para assar o céu.
in Sun Elevation: A altura do sol acima do horizonte (no modo Manual).
in Sun Rotation: A direção do sol em volta do eixo Z (no modo Manual).
in Time of Day: A hora (0 a 24) no modo Hora do dia.
in Day of Year: O dia do ano (1 a 365): a altura do sol muda com as estações.
in Latitude: A latitude do lugar (São Paulo: −23,55°).
in North: A direção do norte em volta do eixo Z.
in Time Speed: Quantas horas passam por segundo de animação (0: parado).
in Sun Disc: Mostra o disco do sol.
in Sun Size: O diâmetro angular do sol.
in Sun Intensity: Multiplica o brilho do sol.
in Altitude: A altitude de quem olha, em metros.
in Air: A densidade do ar (Rayleigh): o azul do céu.
in Aerosol Density: A densidade de poeira e névoa (Mie): o halo em volta do sol.
in Ozone: A densidade do ozônio: o azul do céu no crepúsculo.
in Moon: Mostra a lua.
in Moon Phase: A fase da lua (0 nova, 0,5 cheia, 1 nova de novo).
in Moon Size: O diâmetro angular da lua.
in Moon Intensity: O brilho da lua.
in Stars: O brilho das estrelas (aparecem só à noite).
in Star Density: Quantas estrelas.
in Night Brightness: O brilho do céu à noite.
in Clouds: Liga as nuvens volumétricas.
in Coverage: Quanto do céu as nuvens cobrem.
in Cloud Density: A densidade das nuvens: maior deixa as nuvens mais escuras e opacas.
in Cloud Altitude: A altura da base das nuvens, em metros.
in Cloud Thickness: A espessura da camada de nuvens, em metros.
in Cloud Scale: O tamanho das formas das nuvens.
in Cloud Detail: O detalhe fino das bordas das nuvens.
in Wind Direction: Para onde o vento leva as nuvens.
in Wind Speed: A velocidade do vento: as nuvens andam com a animação.
in Cloud Albedo: A brancura das nuvens (quanto da luz elas espalham).
out Color: A cor do céu na direção do raio: ligue à Cor do Fundo.
- O céu é assado numa imagem e refeito só quando um ajuste muda; com vento, a cada quadro tocado.
> Só do Tlender: a Textura de céu é a equivalente do Blender.
@example TlShaderNodeSky:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node TlShaderNodeRainInfo
@tags chuva molhado poca agua goteira escorrer
O que a chuva da cena (aba Mundo > Chuva) diz sobre este ponto: se está molhado, se há poça, água escorrendo e se a chuva chega até ele.
in Normal: A normal usada nas ondulações das poças (sem ligação, a da superfície).
out Wetness: Quanto o ponto está molhado (0 a 1), contando o tempo para molhar.
out Puddle: A poça d'água no ponto (onde a água junta).
out Flow: Quanta água corre por ali (morro abaixo, beiradas de telhado).
out Streaks: Filetes de água escorrendo em rampas e paredes.
out Exposed: 1 onde a chuva cai, 0 debaixo de um telhado.
out Normal: A normal com as ondulações das gotas nas poças.
> Só do Tlender.
@example TlShaderNodeRainInfo:Puddle > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetSurface
@tags molhado chuva agua poca revestimento
Superfície molhada: transforma a cor, a rugosidade e a normal secas nas molhadas pela chuva (mais escuras, lisas e com uma película d'água), para ligar num Principled.
in Color: A cor seca.
in Roughness: A rugosidade seca.
in Normal: A normal seca (sem ligação, a da superfície).
in Porosity: Quanto o material absorve água: o poroso escurece mais (concreto, terra).
in Wetness: Umidade a mais, somada à da chuva e ao atributo "wetness".
out Color: A cor molhada.
out Roughness: A rugosidade molhada.
out Normal: A normal molhada.
out Coat: O peso do revestimento: a película d'água.
out Coat Roughness: A rugosidade da película d'água.
out Coat Normal: A normal da película, com as ondulações das poças.
out Wetness: Quanto o ponto está molhado.
out Puddle: A poça no ponto.
> Só do Tlender.
@example ShaderNodeTexNoise:Color > TlShaderNodeWetSurface:Color; TlShaderNodeWetSurface:Color > ShaderNodeBsdfPrincipled:Base Color; TlShaderNodeWetSurface:Roughness > ShaderNodeBsdfPrincipled:Roughness; TlShaderNodeWetSurface:Coat > ShaderNodeBsdfPrincipled:Coat Weight; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexRainRipples
@tags chuva ondulacao gotas poca aneis
Ondulações da chuva: anéis que nascem e somem nas poças, animados pelo tempo da cena.
in Normal: A normal de base (sem ligação, a da superfície).
in Scale: O tamanho dos anéis.
in Intensity: Quantas gotas caem (a densidade dos anéis).
in Strength: A força do relevo.
out Height: A altura das ondulações.
out Normal: A normal com as ondulações: ligue à Normal de um shader.
> Só do Tlender.
@example TlShaderNodeTexRainRipples:Normal > ShaderNodeBsdfPrincipled:Normal; ShaderNodeBsdfPrincipled:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeTexRainDrops
@tags chuva gotas vidro janela parede escorrer molhado rastro condensacao
Gotas escorrendo: gotas de chuva numa superfície, como numa janela: gotinhas que ficam e gotas maiores que descem por caminhos irregulares, parando e deslizando, e deixam um rastro molhado com gotinhas. Elas sempre descem no espaço do mundo (o -Z projetado na superfície): numa superfície plana nenhuma escorre. Animadas pelo tempo da cena.
in Normal: A normal de base (sem ligação, a da superfície).
in Size: O tamanho das células das gotas, em metros (uma gota que escorre tem uns 40% dele de raio).
in Density: Quantas gotas pequenas ficam na superfície.
in Running: Quantas gotas maiores escorrem.
in Speed: A velocidade das gotas que escorrem (1: uns 5 cm/s com as paradas).
in Trail: Quanta água as gotas que escorrem deixam para trás.
in Strength: A força da normal das gotas.
in Time: Segundos somados ao tempo da cena (janelas diferentes com gotas em momentos diferentes).
in Factor: Quanto da superfície tem gotas (ligue o Exposto à chuva das Informações da chuva).
out Height: A altura da água das gotas.
out Drops: Onde há gotas.
out Trail: O rastro molhado das gotas que escorreram.
out Wetness: A água na superfície: gotas e rastros.
out Normal: A normal através das gotas: ligue à Normal de um BSDF Vidro (a refração das gotas) ou à Normal do revestimento de um BSDF Principled (paredes).
> Só do Tlender. Com a chuva ligada e Molhar todos os materiais, as paredes e janelas que a chuva alcança já ganham estas gotas (Mundo > Chuva > Gotas nas paredes e janelas).
@example TlShaderNodeTexRainDrops:Normal > ShaderNodeBsdfGlass:Normal; ShaderNodeBsdfGlass:BSDF > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeWetShader
@tags molhado chuva agua umido encharcado filme gotas poca escuro brilho
Shader molhado: encaixe no fim da cadeia de shaders: entra o Shader e sai o mesmo shader molhado. As partes difusas escurecem (a água enche os poros), as brilhantes ficam mais lisas, um filme d'água fica por cima e, nas paredes e vidros, gotas. Só os lobos do Shader que entra mudam: os outros nodes do material continuam como estão. Com Pela chuva, o molhado é o da chuva no ponto (o que ela alcança, as poças, o molhado próprio e as gotas simuladas dos objetos que se movem) vezes o Fator; sem a chuva na cena (ou na Prévia do material), o Fator é o molhado. Funciona no Render X, no Ray Tracing, no Tempo real e na viewport renderizada.
in Shader: O shader seco (um BSDF Principled, uma mistura...).
in Factor: Quanto molhar (com a chuva: multiplica o molhado dela; sem a chuva: é o molhado).
in Porosity: Quanto o difuso escurece molhado (0,5: o da chuva; tecido e terra mais, plástico menos).
in Wet Roughness: A rugosidade das partes brilhantes quando encharcadas.
in Water Film: A força do filme d'água por cima (o reflexo da água).
in Drops: Gotas nas paredes e vidros (e, nos objetos que se movem, as gotas simuladas).
in Drop Size: O tamanho das gotas, em metros.
out Shader: O shader molhado: ligue à Superfície da Saída do material.
out Mask: Onde está molhado (0 a 1): para misturar outras coisas pelo molhado.
prop Pela chuva: Ligado: o molhado da chuva vezes o Fator; desligado: o Fator.
> Só do Tlender: não vai para o .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeWetShader:Shader; TlShaderNodeWetShader:Shader > ShaderNodeOutputMaterial:Surface

@node TlShaderNodeSnowShader
@tags neve nevar inverno branco acumulo cobertura gelo
Shader com neve: encaixe no fim da cadeia de shaders: entra o Shader e sai o shader com a neve por cima onde ela junta (um difuso branco e áspero com o brilho dos cristais). Só os lobos do Shader que entra mudam. Com Pela neve e a neve ligada (Mundo > Chuva > Tipo: Neve), a cobertura é a da neve no ponto (as superfícies que ela alcança, viradas para cima, crescendo com o tempo; nos objetos que se movem, a neve que juntou neles) vezes o Fator; sem ela, o Fator cobre as superfícies viradas para cima até o Ângulo.
in Shader: O shader de baixo.
in Factor: Quanta neve (com a neve: multiplica a cobertura; sem ela: a cobertura).
in Color: A cor da neve.
in Angle: Superfícies mais inclinadas que isto não guardam neve (sem a neve da cena).
out Shader: O shader com a neve: ligue à Superfície da Saída do material.
out Mask: Onde há neve (0 a 1).
prop Pela neve: Ligado: a cobertura da neve da cena vezes o Fator; desligado: o Fator pelo Ângulo.
> Só do Tlender: não vai para o .blend.
@example ShaderNodeBsdfPrincipled:BSDF > TlShaderNodeSnowShader:Shader; TlShaderNodeSnowShader:Shader > ShaderNodeOutputMaterial:Surface

@node ShaderNodeOutputWorld
@tags saida do mundo world fundo ceu
O fim da árvore do Mundo: o fundo da cena e a luz que vem dele.
in Surface: O shader do fundo (um Fundo).
in Volume: Um volume que preenche toda a cena (névoa).
@example ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

@node ShaderNodeBackground
@tags fundo mundo ceu luz ambiente
A luz do fundo do Mundo: a cor (ou um HDRI) vista ao fundo e que ilumina a cena.
in Color: A cor do céu (ligue uma Textura de ambiente para um HDRI).
in Strength: A intensidade da luz do céu.
out Background: O shader de fundo: ligue na Superfície da Saída do mundo.
@example ShaderNodeTexGradient:Color > ShaderNodeBackground:Color; ShaderNodeBackground:Background > ShaderNodeOutputWorld:Surface

# ---------------------------------------------------------------- Compositor

@node CompositorNodeRLayers
@tags camadas de render passes imagem profundidade normal render
A imagem renderizada (F12) e os passes dela: o começo da árvore de composição.
out Image: A imagem do render.
out Alpha: O alfa do render.
out Depth: A profundidade (distância à câmera), para o Desfoque de lente e o Combinar por profundidade.
out Normal: A normal do primeiro acerto.
out DiffCol: A cor difusa (albedo) sem iluminação.
out Noisy Image: A imagem antes do denoiser.
out Vector: Os vetores de movimento (Saída > Passes > Vector), para o Desfoque vetorial.
out Denoising Normal: A normal guia do denoiser.
out Denoising Albedo: O albedo guia do denoiser.
out AO: A oclusão de ambiente (Camadas de render > AO).
out Shadow Catcher: A sombra que os objetos fazem nos shadow catchers (1 = sem sombra), para escurecer o vídeo de fundo.
out TlObjectMatte: A máscara dos objetos renderizados (sem os shadow catchers e os holdouts).
out TlCatcherMatte: A máscara dos shadow catchers: onde eles cobrem a imagem.
out TlVolume: O passe de Volume: o que a fumaça, o fogo e a névoa emitem e espalham, vistos da câmera (ligue Saída > Passe de volume). A imagem menos ele é o resto da cena.
@example CompositorNodeRLayers:Image > NodeGroupOutput:Image

@node CompositorNodeImage
@tags imagem arquivo foto fundo
Uma imagem de arquivo (ou da cena) para a composição: fundos, texturas, logotipos.
out Image: A imagem.
out Alpha: O alfa da imagem.
@example CompositorNodeImage:Image > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeRGB
@tags cor constante
Uma cor constante (em toda a imagem).
out Color: A cor escolhida.
@example CompositorNodeRGB:Color > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeBokehImage
@tags imagem de bokeh laminas abertura
Gera a forma do bokeh (a abertura da lente) para o Desfoque bokeh.
in Flaps: O número de lâminas da abertura.
in Angle: A rotação da forma.
in Roundness: O arredondamento das lâminas (1 = círculo).
in Catadioptric Size: O buraco no meio (lentes catadióptricas: bokeh em anel).
in Color Shift: A aberração cromática na borda.
out Image: A forma do bokeh.
@example CompositorNodeBokehImage:Image > CompositorNodeBokehBlur:Bokeh; CompositorNodeRLayers:Image > CompositorNodeBokehBlur:Image; CompositorNodeBokehBlur:Image > NodeGroupOutput:Image

@node NodeGroupOutput
@tags saida do grupo composto resultado final
O resultado da composição (Blender 5.x): é a imagem que o F12 mostra e o Ctrl+F12 grava.
in Image: A imagem final.
@example CompositorNodeRLayers:Image > NodeGroupOutput:Image

@node CompositorNodeViewer
@tags visualizador viewer previa fundo
Mostra uma imagem no fundo do Compositor e no Editor de imagem, sem mudar o resultado. Ctrl+Shift+clique num node liga a saída dele aqui.
in Image: A imagem a ver.
@example CompositorNodeRLayers:Depth > CompositorNodeNormalize:Value; CompositorNodeNormalize:Value > CompositorNodeViewer:Image

@node CompositorNodeOutputFile
@tags saida de arquivo gravar exr png quadros
Grava a imagem que chega num arquivo a cada render (o caminho fica no node; #### é o quadro), no formato da aba Saída.
in Image: A imagem gravada.
@example CompositorNodeRLayers:Image > CompositorNodeOutputFile:Image

@node CompositorNodeAlphaOver
@tags sobreposicao alfa over juntar camadas
Põe uma imagem por cima de outra pelo alfa da de cima.
in Background: A imagem de baixo.
in Foreground: A imagem de cima (com alfa).
in Straight Alpha: A imagem de cima tem alfa direto (não pré-multiplicado).
@example CompositorNodeImage:Image > CompositorNodeAlphaOver:Background; CompositorNodeRLayers:Image > CompositorNodeAlphaOver:Foreground; CompositorNodeAlphaOver:Image > NodeGroupOutput:Image

@node CompositorNodeCurveRGB
@tags curvas rgb cor contraste
Curvas de cor por canal na imagem, com níveis de preto e branco.
prop Extensão: Fora dos pontos: Estender horizontal ou Estender extrapolado.
in Black Level: A cor que vira preto.
in White Level: A cor que vira branco.
@example CompositorNodeRLayers:Image > CompositorNodeCurveRGB:Image; CompositorNodeCurveRGB:Image > NodeGroupOutput:Image

@node CompositorNodeColorBalance
@tags balanco de cor lift gamma gain cdl correcao de cor ponto branco
Correção de cor: Lift/Gamma/Gain (sombras, meios-tons, realces), Offset/Power/Slope (ASC-CDL) ou ponto branco (temperatura e tinta).
in Base Lift: Clareia ou escurece as sombras.
in Color Lift: A cor das sombras.
in Base Gamma: Os meios-tons.
in Color Gamma: A cor dos meios-tons.
in Base Gain: Os realces.
in Color Gain: A cor dos realces.
in Base Offset: Soma a toda a imagem.
in Color Offset: A cor somada.
in Base Power: O expoente.
in Color Power: O expoente por canal.
in Base Slope: Multiplica a imagem.
in Color Slope: A multiplicação por canal.
in Input Temperature: A temperatura de cor da luz da cena.
in Input Tint: O desvio verde-magenta da luz da cena.
in Output Temperature: A temperatura que a imagem deve ter.
in Output Tint: O desvio verde-magenta que a imagem deve ter.
@example CompositorNodeRLayers:Image > CompositorNodeColorBalance:Image; CompositorNodeColorBalance:Image > NodeGroupOutput:Image

@node CompositorNodeHueSat
@tags matiz saturacao valor hsv
Ajusta matiz, saturação e valor da imagem.
in Hue: Gira a matiz (0,5 não muda).
in Saturation: Multiplica a saturação.
in Value: Multiplica o brilho.
@example CompositorNodeRLayers:Image > CompositorNodeHueSat:Image; CompositorNodeHueSat:Image > NodeGroupOutput:Image

@node CompositorNodeBrightContrast
@tags brilho contraste
Ajusta o brilho e o contraste da imagem.
in Brightness: Soma ao brilho.
in Contrast: Aumenta ou diminui o contraste.
@example CompositorNodeRLayers:Image > CompositorNodeBrightContrast:Image; CompositorNodeBrightContrast:Image > NodeGroupOutput:Image

@node CompositorNodeExposure
@tags exposicao stops ev
Muda a exposição em stops: +1 dobra a luz, −1 a corta pela metade.
in Exposure: Os stops de exposição.
@example CompositorNodeRLayers:Image > CompositorNodeExposure:Image; CompositorNodeExposure:Image > NodeGroupOutput:Image

@node CompositorNodeInvert
@tags inverter negativo alfa
Inverte a cor e/ou o alfa da imagem.
in Color: A imagem a inverter.
in Invert Color: Inverte as cores.
in Invert Alpha: Inverte o alfa.
out Color: A imagem invertida.
@example CompositorNodeRLayers:Image > CompositorNodeInvert:Color; CompositorNodeInvert:Color > NodeGroupOutput:Image

@node CompositorNodeRGBToBW
@tags preto e branco cinza luminancia
Converte a imagem em cinza pela luminância.
out Val: A imagem em cinza.
@example CompositorNodeRLayers:Image > CompositorNodeRGBToBW:Image; CompositorNodeRGBToBW:Val > NodeGroupOutput:Image

@node CompositorNodePosterize
@tags posterizar niveis faixas
Reduz o número de tons por canal (efeito pôster).
in Steps: Quantos tons por canal.
@example CompositorNodeRLayers:Image > CompositorNodePosterize:Image; CompositorNodePosterize:Image > NodeGroupOutput:Image

@node CompositorNodeSetAlpha
@tags definir alfa mascara recorte
Troca o alfa da imagem por uma máscara.
in Alpha: O novo alfa (uma máscara).
in Type: Aplicar máscara (multiplica o alfa) ou Substituir alfa.
@example CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeEllipseMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeTonemap
@tags mapeamento de tons hdr tonemap fotorreceptor
Comprime uma imagem HDR (com valores acima de 1) para a tela: Simples (Reinhard) ou Fotorreceptor.
in Key: O cinza médio desejado (Simples).
in Balance: Equilibra as luzes e sombras (Simples).
in Gamma: O gama da saída (Simples).
in Intensity: O brilho (Fotorreceptor).
in Contrast: O contraste (Fotorreceptor).
in Light Adaptation: Adapta cada pixel à luz local.
in Chromatic Adaptation: Corrige a cor da luz.
@example CompositorNodeRLayers:Image > CompositorNodeTonemap:Image; CompositorNodeTonemap:Image > NodeGroupOutput:Image

@node CompositorNodeBlur
@tags desfoque blur gaussiano
Desfoca a imagem (gaussiano, caixa, tenda...), com tamanho em pixels em X e Y.
in Size: O raio do desfoque em pixels, em X e em Y.
in Extend Bounds: Aumenta a imagem para o desfoque passar da borda.
in Separable: Desfoca em X e depois em Y (mais rápido; o mesmo resultado nos tipos separáveis).
@example CompositorNodeRLayers:Image > CompositorNodeBlur:Image; CompositorNodeBlur:Image > NodeGroupOutput:Image

@node CompositorNodeBokehBlur
@tags desfoque bokeh lente
Desfoca com uma forma de bokeh (de uma Imagem de bokeh).
in Bokeh: A forma do bokeh.
in Size: O tamanho do desfoque.
in Mask: Onde desfocar.
in Extend Bounds: Aumenta a imagem para o desfoque passar da borda.
@example CompositorNodeBokehImage:Image > CompositorNodeBokehBlur:Bokeh; CompositorNodeRLayers:Image > CompositorNodeBokehBlur:Image; CompositorNodeBokehBlur:Image > NodeGroupOutput:Image

@node CompositorNodeDefocus
@tags desfoque de lente dof profundidade de campo foco
Profundidade de campo na composição: desfoca pela profundidade, com a forma das lâminas e o f-stop.
in Z: A profundidade (o passe Depth) ou um raio de desfoque direto.
in bokeh: A forma do bokeh (número de lâminas ou círculo).
in angle: A rotação das lâminas.
in f_stop: A abertura: menor desfoca mais (128 quase não desfoca).
in blur_max: O raio máximo em pixels.
in use_zbuffer: Usa a profundidade da câmera (com o foco da câmera); desligado, o Z é o raio.
in z_scale: Multiplica o Z quando ele é o raio.
@example CompositorNodeRLayers:Image > CompositorNodeDefocus:Image; CompositorNodeRLayers:Depth > CompositorNodeDefocus:Z; CompositorNodeDefocus:Image > NodeGroupOutput:Image

@node CompositorNodeGlare
@tags brilho glare bloom riscos fantasmas estrela raios de sol
Brilhos das partes claras: Bloom, Riscos (estrela de lente), Fantasmas, Brilho de névoa, Estrela simples e Raios de sol.
in Type: O tipo de brilho.
in Quality: Alta, Média ou Baixa (resolução do cálculo).
in Highlights Threshold: O brilho a partir do qual um pixel brilha.
in Highlights Smoothness: Suaviza a passagem pelo limiar.
in Clamp Highlights: Limita o brilho dos realces.
in Maximum Highlights: O brilho máximo dos realces.
in Strength: A força do brilho somado.
in Saturation: A saturação do brilho.
in Tint: A cor do brilho.
in Size: O tamanho do Bloom e do Brilho de névoa.
in Streaks: Quantos riscos.
in Streaks Angle: A rotação dos riscos.
in Iterations: As passadas (riscos e fantasmas mais longos).
in Fade: Quanto os riscos somem ao longo.
in Color Modulation: A aberração de cor nos riscos e fantasmas.
in Diagonal Star: A estrela simples nas diagonais.
in Jitter: Variação nos raios de sol.
out Glare: Só o brilho.
out Highlights: Só os realces que brilham.
@example CompositorNodeRLayers:Image > CompositorNodeGlare:Image; CompositorNodeGlare:Image > NodeGroupOutput:Image

@node CompositorNodeDenoise
@tags remover ruido denoise oidn
Remove o ruído com o Open Image Denoise, guiado pelo albedo e pela normal.
in Albedo: O albedo guia (o passe Denoising Albedo).
in Normal: A normal guia (o passe Denoising Normal).
in HDR: A imagem tem valores acima de 1.
in Prefilter: Nenhum, Rápido ou Preciso: filtra as guias antes.
in Quality: A qualidade do OIDN (Seguir a cena, Alta, Equilibrada, Rápida).
@example CompositorNodeRLayers:Noisy Image > CompositorNodeDenoise:Image; CompositorNodeRLayers:Denoising Albedo > CompositorNodeDenoise:Albedo; CompositorNodeRLayers:Denoising Normal > CompositorNodeDenoise:Normal; CompositorNodeDenoise:Image > NodeGroupOutput:Image

@node CompositorNodeFilter
@tags filtro nitidez suavizar laplace sobel bordas
Filtros de convolução 3x3: suavizar, nitidez, detectar bordas (Laplace, Sobel, Prewitt, Kirsch) e sombra.
@example CompositorNodeRLayers:Image > CompositorNodeFilter:Image; CompositorNodeFilter:Image > NodeGroupOutput:Image

@node CompositorNodeDilateErode
@tags dilatar erodir mascara expandir encolher pluma
Aumenta (positivo) ou encolhe (negativo) uma máscara, em passos, por limiar, por distância ou com pluma.
in Mask: A máscara.
in Size: Quanto aumenta (positivo) ou encolhe (negativo), em pixels.
in Falloff Size: A largura da transição (Limiar).
in Falloff: A curva da pluma.
out Mask: A máscara dilatada ou erodida.
@example CompositorNodeRLayers:Alpha > CompositorNodeDilateErode:Mask; CompositorNodeDilateErode:Mask > NodeGroupOutput:Image

@node CompositorNodeKuwahara
@tags kuwahara pintura oleo filtro artistico
Filtro de Kuwahara: deixa a imagem com aspecto de pintura a óleo (clássico ou anisotrópico, que segue as bordas).
in Size: O tamanho das pinceladas.
in Uniformity: Quanto as pinceladas se alinham (anisotrópico).
in Sharpness: A nitidez das bordas (anisotrópico).
in Eccentricity: O alongamento das pinceladas (anisotrópico).
in High Precision: Cálculo mais preciso no clássico (imagens grandes).
@example CompositorNodeRLayers:Image > CompositorNodeKuwahara:Image; CompositorNodeKuwahara:Image > NodeGroupOutput:Image

@node CompositorNodePixelate
@tags pixelizar pixel art blocos
Pixeliza a imagem em blocos.
in Color: A imagem.
in Size: O tamanho dos blocos em pixels.
out Color: A imagem pixelizada.
@example CompositorNodeRLayers:Image > CompositorNodePixelate:Color; CompositorNodePixelate:Color > NodeGroupOutput:Image

@node CompositorNodeVecBlur
@tags desfoque vetorial motion blur movimento
Desfoque de movimento pelos vetores de movimento do render (mais barato que o desfoque de movimento do render).
in Speed: Os vetores de movimento (passe Vector).
in Depth: A profundidade, para ordenar o que está na frente.
in Samples: Quantas amostras ao longo do movimento.
in Shutter: O tempo do obturador (quadros).
@example CompositorNodeRLayers:Image > CompositorNodeVecBlur:Image; CompositorNodeRLayers:Vector > CompositorNodeVecBlur:Speed; CompositorNodeRLayers:Depth > CompositorNodeVecBlur:Depth; CompositorNodeVecBlur:Image > NodeGroupOutput:Image

@node CompositorNodeKeying
@tags keying chroma key fundo verde tela verde recorte
Recorta um fundo de cor (tela verde ou azul) com pré e pós-processamento e remoção do reflexo verde.
in Key Color: A cor do fundo a recortar.
in Preprocess Blur Size: Desfoca a imagem antes (tira ruído do fundo).
in Key Balance: O equilíbrio entre os outros canais no cálculo.
in Black Level: Abaixo disso, a máscara vira 0.
in White Level: Acima disso, a máscara vira 1.
in Edge Search Size: Onde procurar as bordas.
in Edge Tolerance: A tolerância das bordas.
in Garbage Matte: Áreas sempre recortadas.
in Core Matte: Áreas sempre mantidas.
in Postprocess Blur Size: Desfoca a máscara.
in Postprocess Dilate Size: Aumenta ou encolhe a máscara.
in Postprocess Feather Size: A pluma da máscara.
in Feather Falloff: A curva da pluma.
in Despill Strength: Quanto do reflexo da cor do fundo é tirado.
in Despill Balance: O equilíbrio da remoção.
out Matte: A máscara (1 no que fica).
out Edges: As bordas encontradas.
@example CompositorNodeImage:Image > CompositorNodeKeying:Image; CompositorNodeKeying:Image > NodeGroupOutput:Image

@node CompositorNodeChromaMatte
@tags chroma key recorte cor
Recorta uma cor pelo ângulo de matiz em volta dela.
in Key Color: A cor a recortar.
in Minimum: O ângulo totalmente recortado.
in Maximum: O ângulo onde o recorte termina.
in Falloff: A suavidade do recorte.
out Matte: A máscara.
@example CompositorNodeImage:Image > CompositorNodeChromaMatte:Image; CompositorNodeChromaMatte:Image > NodeGroupOutput:Image

@node CompositorNodeEllipseMask
@tags mascara eliptica circulo vinheta
Desenha uma elipse numa máscara (somando, subtraindo, multiplicando ou invertendo).
in Operation: Como a elipse combina com a máscara de entrada.
in Mask: A máscara de entrada.
in Value: O valor da elipse.
in Position: O centro (0 a 1).
in Size: A largura e a altura (fração da imagem).
in Rotation: A rotação.
@example CompositorNodeEllipseMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeBoxMask
@tags mascara retangular retangulo
Desenha um retângulo numa máscara.
in Operation: Como o retângulo combina com a máscara de entrada.
in Mask: A máscara de entrada.
in Value: O valor do retângulo.
in Position: O centro (0 a 1).
in Size: A largura e a altura (fração da imagem).
in Rotation: A rotação.
@example CompositorNodeBoxMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeTransform
@tags transformar mover girar escalar
Move, gira e escala a imagem de uma vez.
in X: O deslocamento em X (pixels).
in Y: O deslocamento em Y (pixels).
in Angle: A rotação.
in Scale: A escala.
@example CompositorNodeRLayers:Image > CompositorNodeTransform:Image; CompositorNodeTransform:Image > NodeGroupOutput:Image

@node CompositorNodeScale
@tags escala redimensionar tamanho
Redimensiona a imagem: relativo, absoluto, para o tamanho da cena ou do render.
in Type: Relativo (fator), Absoluto (pixels), Tamanho da cena ou Tamanho do render.
in X: O fator ou a largura.
in Y: O fator ou a altura.
in Frame Type: No tamanho do render: Esticar, Ajustar ou Cortar.
@example CompositorNodeImage:Image > CompositorNodeScale:Image; CompositorNodeScale:Image > NodeGroupOutput:Image

@node CompositorNodeTranslate
@tags mover deslocar
Move a imagem em pixels.
in X: O deslocamento em X.
in Y: O deslocamento em Y.
@example CompositorNodeRLayers:Image > CompositorNodeTranslate:Image; CompositorNodeTranslate:Image > NodeGroupOutput:Image

@node CompositorNodeRotate
@tags girar rotacao
Gira a imagem em volta do centro.
in Angle: O ângulo.
@example CompositorNodeRLayers:Image > CompositorNodeRotate:Image; CompositorNodeRotate:Image > NodeGroupOutput:Image

@node CompositorNodeCrop
@tags recortar cortar crop
Recorta um retângulo da imagem.
in X: A borda esquerda (pixels).
in Y: A borda de baixo (pixels).
in Width: A largura.
in Height: A altura.
in Alpha Crop: Mantém o tamanho e deixa o resto transparente.
@example CompositorNodeRLayers:Image > CompositorNodeCrop:Image; CompositorNodeCrop:Image > NodeGroupOutput:Image

@node CompositorNodeFlip
@tags espelhar inverter flip
Espelha a imagem na horizontal e/ou na vertical.
in Flip X: Espelha na horizontal.
in Flip Y: Espelha na vertical.
@example CompositorNodeRLayers:Image > CompositorNodeFlip:Image; CompositorNodeFlip:Image > NodeGroupOutput:Image

@node CompositorNodeLensdist
@tags distorcao de lente barril almofada aberracao cromatica
Distorção de lente (barril ou almofada) e aberração cromática.
in Distortion: Positivo dá barril, negativo almofada.
in Dispersion: A aberração cromática (canais separados nas bordas).
in Jitter: Suaviza a dispersão com amostras aleatórias.
in Fit: Escala para a imagem cobrir o quadro.
@example CompositorNodeRLayers:Image > CompositorNodeLensdist:Image; CompositorNodeLensdist:Image > NodeGroupOutput:Image

@node CompositorNodeSeparateColor
@tags separar cor canais rgb hsv ycbcr yuv
Separa a imagem em canais: RGB, HSV, HSL, YCbCr ou YUV, e o alfa.
prop Modo: O espaço dos canais.
prop Modo YCbCr: A norma do YCbCr (ITU 601, ITU 709 ou JPEG).
out Red: O 1º canal.
out Green: O 2º canal.
out Blue: O 3º canal.
out Alpha: O alfa.
@example CompositorNodeRLayers:Image > CompositorNodeSeparateColor:Image; CompositorNodeSeparateColor:Red > NodeGroupOutput:Image

@node CompositorNodeCombineColor
@tags combinar cor canais
Junta canais numa imagem (RGB, HSV, HSL, YCbCr ou YUV) com alfa.
prop Modo: O espaço dos canais.
prop Modo YCbCr: A norma do YCbCr.
in Red: O 1º canal.
in Green: O 2º canal.
in Blue: O 3º canal.
@example CompositorNodeRLayers:Alpha > CompositorNodeCombineColor:Red; CompositorNodeCombineColor:Image > NodeGroupOutput:Image

@node CompositorNodeZcombine
@tags combinar por profundidade z depth juntar renders
Junta duas imagens pelo que está mais perto da câmera em cada pixel.
in A: A primeira imagem.
in Depth A: A profundidade da primeira.
in B: A segunda imagem.
in Depth B: A profundidade da segunda.
in Use Alpha: Mistura pelo alfa da imagem da frente.
in Anti-Alias: Suaviza a borda entre as duas.
out Result: A imagem combinada.
out Depth: A profundidade combinada.
@example CompositorNodeRLayers:Image > CompositorNodeZcombine:A; CompositorNodeRLayers:Depth > CompositorNodeZcombine:Depth A; CompositorNodeZcombine:Result > NodeGroupOutput:Image

@node CompositorNodeSwitch
@tags alternar switch escolher
Escolhe uma de duas imagens por uma caixa.
in Switch: Ligado escolhe a imagem Ligado.
in Off: A imagem quando desligado.
in On: A imagem quando ligado.
@example CompositorNodeRLayers:Image > CompositorNodeSwitch:On; CompositorNodeSwitch:Image > NodeGroupOutput:Image

@node CompositorNodeSplit
@tags dividir antes depois comparar
Mostra duas imagens divididas por uma linha (comparar antes e depois).
in Position: O ponto da linha (0 a 1).
in Rotation: O ângulo da linha.
in Image: A primeira imagem.
in Image_001: A segunda imagem.
@example CompositorNodeRLayers:Image > CompositorNodeSplit:Image; CompositorNodeRLayers:Noisy Image > CompositorNodeSplit:Image_001; CompositorNodeSplit:Image > NodeGroupOutput:Image

@node CompositorNodeMovieClip
@tags clipe filme video tracking fundo
O quadro de um clipe de filme (Editor de clipe) no quadro atual da cena, com a estabilização 2D dele.
out Image: O quadro do clipe.
out Alpha: O alfa do clipe.
out Offset X: O deslocamento horizontal da estabilização 2D neste quadro.
out Offset Y: O deslocamento vertical da estabilização 2D neste quadro.
out Scale: A escala da estabilização 2D neste quadro.
out Angle: A rotação da estabilização 2D neste quadro.
@example CompositorNodeMovieClip:Image > NodeGroupOutput:Image

@node CompositorNodeMovieDistortion
@tags lente distorcao tracking clipe
Tira ou põe a distorção da lente do clipe (pela câmera resolvida no tracking): tire para trabalhar e ponha de volta antes de mesclar com o vídeo.
in Image: A imagem.
in Type: Remover distorção ou Distorcer.
out Image: A imagem com a distorção tirada ou posta.
@example CompositorNodeRLayers:Image > CompositorNodeMovieDistortion:Image; CompositorNodeMovieDistortion:Image > NodeGroupOutput:Image

@node CompositorNodeStabilize
@tags estabilizar tremor tracking clipe
Estabiliza a imagem pela estabilização 2D do clipe (os trackers de estabilização do Editor de clipe).
in Image: A imagem.
in Interpolation: Como os pixels são lidos depois de mover: Mais próximo, Bilinear ou Bicúbica.
in Invert: Faz o inverso: põe o tremor de volta (para juntar um render estabilizado com o vídeo original).
out Image: A imagem estabilizada.
@example CompositorNodeMovieClip:Image > CompositorNodeStabilize:Image; CompositorNodeStabilize:Image > NodeGroupOutput:Image

@node TlCompositorNodeTrackComposite
@tags tracking mesclar video sombra grao composicao
Mesclar com o clipe (do Tlender): põe o render por cima do vídeo trackeado com a distorção da lente, o desfoque, o grão e a cor do vídeo, e escurece o vídeo pela sombra dos objetos. O Tudo automático do tracking monta a árvore com ele.
in Image: O render (Camadas de render > Imagem).
in Matte: A máscara dos objetos (sem ligação, o alfa do render).
in Shadow: A sombra nos shadow catchers (1 = sem sombra).
in Plate: O vídeo de fundo (Clipe de filme).
in Shadow Strength: Quanto a sombra escurece o vídeo.
in Grain: O grão medido no vídeo posto no render (0: sem grão).
in Blur: O desfoque medido no vídeo aplicado ao render.
in Color Match: Quanto a cor do render é igualada à do vídeo.
in Distort: Aplica a distorção da lente do clipe ao render.
out Image: O render mesclado com o vídeo.
> Só do Tlender.
@example CompositorNodeRLayers:Image > TlCompositorNodeTrackComposite:Image; CompositorNodeMovieClip:Image > TlCompositorNodeTrackComposite:Plate; TlCompositorNodeTrackComposite:Image > NodeGroupOutput:Image

@node CompositorNodeMask
@tags mascara rotoscopia roto recorte
A máscara de rotoscopia (editor Rotoscopia) no quadro atual, como uma imagem em cinza.
in Size Source: Cena (o tamanho do render) ou Fixo (a Largura e a Altura).
in Size X: A largura em pixels no tamanho Fixo.
in Size Y: A altura em pixels no tamanho Fixo.
in Feather: Usa a pluma das formas.
in Motion Blur: Desfoca as formas que se movem pelo obturador.
in Motion Blur Samples: Quantas amostras no tempo.
in Motion Blur Shutter: A abertura do obturador, em quadros.
out Mask: A máscara (0 a 1).
@example CompositorNodeRLayers:Image > CompositorNodeSetAlpha:Image; CompositorNodeMask:Mask > CompositorNodeSetAlpha:Alpha; CompositorNodeSetAlpha:Image > NodeGroupOutput:Image

@node CompositorNodeCryptomatteV2
@tags cryptomatte matte id objeto material asset mascara recorte selecionar conta-gotas
O matte de objetos, materiais ou assets escolhidos pelo nome, tirado dos passes de ID do render (Cryptomatte), com as bordas suavizadas.
in Image: A imagem que sai recortada pelo matte.
in Layer: De onde vêm os nomes: Objeto, Material ou Asset (o objeto pai de todos).
out Image: A imagem multiplicada pelo matte (com alfa).
out Matte: O matte (0 a 1).
out Pick: Uma cor por objeto, para ver o que o conta-gotas pega.
- Os nomes ficam na lista do node: marque na lista, digite separados por vírgula, ou use o conta-gotas e clique no objeto no fundo do Compositor (Ctrl + clique tira).
- Precisa de um render (F12); os mesmos passes vão para o EXR multicamada com Saída > Cryptomatte ligado.
@example CompositorNodeRLayers:Image > CompositorNodeCryptomatteV2:Image; CompositorNodeCryptomatteV2:Image > NodeGroupOutput:Image

@node CompositorNodeNormalize
@tags normalizar profundidade intervalo
Leva os valores da imagem para 0 a 1 (do menor ao maior): ver a profundidade.
in Value: Os valores (um passe como a profundidade).
out Value: Os valores de 0 a 1.
@example CompositorNodeRLayers:Depth > CompositorNodeNormalize:Value; CompositorNodeNormalize:Value > CompositorNodeViewer:Image

# ---------------------------------------------------------------- AnimGraph

@node AnimGraph.Output
@tags pose de saida resultado animgraph
O fim do grafo: a pose que chega aqui é a da armature em cada quadro (antes das restrições).
in Pose: A pose final.
@example AnimGraph.Clip:Pose > AnimGraph.Output:Pose

@node AnimGraph.Clip
@tags tocar clipe action animacao loop
Toca uma action com o próprio relógio: taxa, laço, início, espelhar e "no lugar" (tira o movimento horizontal da raiz) ficam no node.
in Multiplicador: Multiplica a taxa (ligue um parâmetro para acelerar e desacelerar).
@example AnimGraph.Clip:Pose > AnimGraph.Output:Pose

@node AnimGraph.ClipAtTime
@tags clipe no tempo pose fixa scrub
A pose de uma action num tempo escolhido (em quadros, ou de 0 a 1 do intervalo com "normalizado"): mirar, poses dirigidas por parâmetros.
in Tempo: O tempo lido da action.
@example AnimGraph.Parameter:Value > AnimGraph.ClipAtTime:Tempo; AnimGraph.ClipAtTime:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendSpace1D
@tags blend space 1d locomocao andar correr velocidade
Clipes postos numa linha (parado, andar, correr) e misturados pela posição X, com as fases sincronizadas para os passos não escorregarem.
in X: A posição na linha (por exemplo a velocidade).
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendSpace2D
@tags blend space 2d direcao velocidade estrafe
Clipes postos num plano e misturados pela posição (X, Y): direção e velocidade da locomoção.
in X: A posição horizontal (por exemplo a direção).
in Y: A posição vertical (por exemplo a velocidade).
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace2D:X; AnimGraph.Parameter#2:Value > AnimGraph.BlendSpace2D:Y; AnimGraph.BlendSpace2D:Pose > AnimGraph.Output:Pose

@node AnimGraph.RandomClip
@tags clipe aleatorio idle variacao
Escolhe um clipe da lista ao acaso (pelo peso de cada um) a cada vez que o atual termina: variações de parado.
@example AnimGraph.RandomClip:Pose > AnimGraph.Output:Pose

@node AnimGraph.Keyed
@tags animacao com keyframes camadas keys
A animação com keyframes do próprio objeto (as camadas), como pose do grafo.
@example AnimGraph.Keyed:Pose > AnimGraph.Output:Pose

@node AnimGraph.RestPose
@tags pose de repouso rest
A pose de repouso da armature.
@example AnimGraph.RestPose:Pose > AnimGraph.Output:Pose

@node AnimGraph.Blend
@tags misturar poses blend alfa
Mistura duas poses pelo alfa (rotações por quatérnio).
in A: A pose quando o alfa é 0.
in B: A pose quando o alfa é 1.
in Alfa: Quanto de B.
@example AnimGraph.Clip:Pose > AnimGraph.Blend:A; AnimGraph.Clip#2:Pose > AnimGraph.Blend:B; AnimGraph.Parameter:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendByBool
@tags misturar por booleano condicao
Troca entre duas poses por um booleano, com uma transição suave (o tempo de mistura fica no node).
in Ativo: O booleano (um parâmetro): diferente de 0 escolhe Verdadeiro.
in Verdadeiro: A pose quando ativo.
in Falso: A pose quando não.
@example AnimGraph.Parameter:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.Clip:Pose > AnimGraph.BlendByBool:Verdadeiro; AnimGraph.RestPose:Pose > AnimGraph.BlendByBool:Falso; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.BlendByInt
@tags misturar por indice escolher pose
Escolhe uma de várias poses pelo índice, com transição suave. Acrescente ou tire entradas no node.
in Índice: Qual pose (0 é a primeira entrada de pose).
@example AnimGraph.Parameter:Value > AnimGraph.BlendByInt:Índice; AnimGraph.BlendByInt:Pose > AnimGraph.Output:Pose

@node AnimGraph.LayeredBlend
@tags mistura por ossos camada parte de cima tronco
Põe uma pose por cima de outra só num ramo de ossos (a partir do osso escolhido no node): acenar andando, atirar correndo.
in Base: A pose do corpo todo.
in Camada: A pose aplicada no ramo.
in Peso: Quanto da camada.
@example AnimGraph.Clip:Pose > AnimGraph.LayeredBlend:Base; AnimGraph.Clip#2:Pose > AnimGraph.LayeredBlend:Camada; AnimGraph.LayeredBlend:Pose > AnimGraph.Output:Pose

@node AnimGraph.ApplyAdditive
@tags aplicar aditivo respirar recuo
Soma uma pose aditiva (a diferença de uma pose a uma referência) por cima da base: respiração, recuo de tiro.
in Base: A pose de base.
in Aditivo: A pose aditiva (de um Criar aditivo).
in Alfa: Quanto do aditivo.
@example AnimGraph.Clip:Pose > AnimGraph.ApplyAdditive:Base; AnimGraph.MakeAdditive:Pose > AnimGraph.ApplyAdditive:Aditivo; AnimGraph.ApplyAdditive:Pose > AnimGraph.Output:Pose

@node AnimGraph.MakeAdditive
@tags criar aditivo diferenca referencia
Faz uma pose aditiva: a pose menos a referência (o que ela muda), para o Aplicar aditivo.
in Pose: A pose.
in Referência: A pose de referência (em geral a de repouso ou o primeiro quadro).
@example AnimGraph.Clip:Pose > AnimGraph.MakeAdditive:Pose; AnimGraph.RestPose:Pose > AnimGraph.MakeAdditive:Referência; AnimGraph.MakeAdditive:Pose > AnimGraph.ApplyAdditive:Aditivo; AnimGraph.ApplyAdditive:Pose > AnimGraph.Output:Pose

@node AnimGraph.StateMachine
@tags maquina de estados transicoes estados condicoes
Estados (uma entrada de pose cada) e transições com condições sobre os parâmetros, por crossfade ou inercialização. Clique em Abrir para editar.
- Um estado "Qualquer estado" leva a um estado de qualquer lugar (morrer, pular).
@example AnimGraph.StateMachine:Pose > AnimGraph.Output:Pose

@node AnimGraph.Mirror
@tags espelhar pose esquerda direita
Troca os lados esquerdo e direito da pose (.L e .R), com a conta exata para ossos sem repouso simétrico.
@example AnimGraph.Clip:Pose > AnimGraph.Mirror:Pose; AnimGraph.Mirror:Pose > AnimGraph.Output:Pose

@node AnimGraph.Speed
@tags velocidade do tempo taxa camera lenta
Muda a velocidade do tempo de tudo o que vem antes (câmera lenta).
in Taxa: A velocidade: 1 normal, 0,5 metade.
@example AnimGraph.Clip:Pose > AnimGraph.Speed:Pose; AnimGraph.Speed:Pose > AnimGraph.Output:Pose

@node AnimGraph.TwoBoneIK
@tags ik dois ossos braco perna alcancar alvo
Dobra um membro de dois ossos (braço, perna) para a ponta alcançar um alvo: um osso ou o ponto X/Y/Z. O polo (osso) aponta o cotovelo.
in X: O X do alvo (quando não há osso alvo), no espaço da armature.
in Y: O Y do alvo.
in Z: O Z do alvo.
@example AnimGraph.Clip:Pose > AnimGraph.TwoBoneIK:Pose; AnimGraph.TwoBoneIK:Pose > AnimGraph.Output:Pose

@node AnimGraph.LookAt
@tags olhar para mirar cabeca olhos
Aponta um eixo de um osso (cabeça, olhos) para um alvo, com um limite de ângulo opcional.
in X: O X do alvo (quando não há osso alvo).
in Y: O Y do alvo.
in Z: O Z do alvo.
@example AnimGraph.Clip:Pose > AnimGraph.LookAt:Pose; AnimGraph.LookAt:Pose > AnimGraph.Output:Pose

@node AnimGraph.TransformBone
@tags transformar osso rotacao local deslocar
Soma (ou substitui) rotação e localização num osso: ajustes procedurais dirigidos por parâmetros.
in Rotação X: A rotação em X (graus).
in Rotação Y: A rotação em Y (graus).
in Rotação Z: A rotação em Z (graus).
in Local X: A localização em X.
in Local Y: A localização em Y.
in Local Z: A localização em Z.
@example AnimGraph.Oscillator:Value > AnimGraph.TransformBone:Rotação Z; AnimGraph.RestPose:Pose > AnimGraph.TransformBone:Pose; AnimGraph.TransformBone:Pose > AnimGraph.Output:Pose

@node AnimGraph.Spring
@tags mola jiggle balanco cauda orelha cabelo
Uma corrente de ossos que atrasa e balança como mola (cauda, orelhas, rabo de cavalo): rigidez, amortecimento e gravidade no node.
@example AnimGraph.Clip:Pose > AnimGraph.Spring:Pose; AnimGraph.Spring:Pose > AnimGraph.Output:Pose

@node AnimGraph.Parameter
@tags parametro variavel controle
O valor de um parâmetro do grafo (número, inteiro, booleano ou gatilho), que tem keys na timeline ou muda na prévia ao vivo.
out Value: O valor do parâmetro.
@example AnimGraph.Parameter:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.Value
@tags valor constante numero
Um número constante.
out Value: O número.
@example AnimGraph.Value:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.Math
@tags matematica somar multiplicar seno
Uma operação em dois números (somar, multiplicar, mínimo, potência, seno, limitar 0-1...).
in A: O primeiro número.
in B: O segundo número.
out Value: O resultado.
@example AnimGraph.Parameter:Value > AnimGraph.Math:A; AnimGraph.Math:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.MapRange
@tags mapear intervalo remapear
Leva um valor de um intervalo para outro (com limite opcional).
in Valor: O valor.
in De mín.: O início do intervalo de entrada.
in De máx.: O fim do intervalo de entrada.
in Para mín.: A saída no início.
in Para máx.: A saída no fim.
out Value: O valor remapeado.
@example AnimGraph.Parameter:Value > AnimGraph.MapRange:Valor; AnimGraph.MapRange:Value > AnimGraph.Blend:Alfa; AnimGraph.Blend:Pose > AnimGraph.Output:Pose

@node AnimGraph.Compare
@tags comparar condicao maior menor igual
Compara A com B (>, <, =, ≠, ≥, ≤) e dá 1 ou 0: dirige um Misturar por booleano.
in A: O primeiro valor.
in B: O segundo valor.
out Value: 1 quando a comparação é verdadeira.
@example AnimGraph.Parameter:Value > AnimGraph.Compare:A; AnimGraph.Compare:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.Logic
@tags logica e ou nao booleano
E, OU, NÃO e OU exclusivo de dois booleanos (diferente de 0 é verdadeiro).
in A: O primeiro booleano.
in B: O segundo booleano.
out Value: O resultado (1 ou 0).
@example AnimGraph.Parameter:Value > AnimGraph.Logic:A; AnimGraph.Logic:Value > AnimGraph.BlendByBool:Ativo; AnimGraph.BlendByBool:Pose > AnimGraph.Output:Pose

@node AnimGraph.Time
@tags tempo do grafo segundos quadros
O tempo do grafo em segundos ou em quadros.
out Value: O tempo.
@example AnimGraph.Time:Value > AnimGraph.ClipAtTime:Tempo; AnimGraph.ClipAtTime:Pose > AnimGraph.Output:Pose

@node AnimGraph.Smooth
@tags suavizar valor mola amortecer
Segue o valor de entrada com uma mola criticamente amortecida: tira os saltos de um parâmetro.
in Valor: O valor seguido.
in Tempo (s): Quanto tempo leva para alcançar.
out Value: O valor suavizado.
@example AnimGraph.Parameter:Value > AnimGraph.Smooth:Valor; AnimGraph.Smooth:Value > AnimGraph.BlendSpace1D:X; AnimGraph.BlendSpace1D:Pose > AnimGraph.Output:Pose

@node AnimGraph.Oscillator
@tags oscilador seno onda triangulo quadrada
Uma onda no tempo (seno, triângulo ou quadrada): balanços e movimentos repetidos.
in Frequência: Ciclos por segundo.
in Amplitude: A altura da onda.
in Fase: Desloca a onda no tempo.
out Value: O valor da onda.
@example AnimGraph.Oscillator:Value > AnimGraph.TransformBone:Rotação Z; AnimGraph.RestPose:Pose > AnimGraph.TransformBone:Pose; AnimGraph.TransformBone:Pose > AnimGraph.Output:Pose

# ---------------------------------------------------------------- Simulação

@node TlSimNodeShapePrimitive
@tags forma primitiva esfera caixa cilindro cone toro capsula emissor colisor
Cria um objeto com uma forma simples, que um emissor ou um colisor usa. O objeto é do node: mova, gire e escale na vista 3D; apagar o node apaga o objeto.
in _shape: A forma: Esfera, Caixa, Cilindro, Cone, Toro ou Cápsula. O gás usa a forma exata, sem passar pela malha.
out Shape: A forma, para um Emissor ou um Colisor.
- Várias formas podem entrar no mesmo emissor.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeShapeObject
@tags forma objeto malha curva cena emissor colisor
Usa uma malha ou curva que já está na cena como forma. O objeto continua seu: o node só aponta para ele, então animação, armature e modificadores valem.
out Shape: A forma do objeto, para um Emissor ou um Colisor.
- Um personagem animado como forma de um Colisor empurra a fumaça, o líquido e o terreno.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeLiquid:Colliders; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeShapeParticles
@tags forma particulas sistema esferas gas faiscas rastro
As partículas de um objeto como forma: o gás sai de uma pequena esfera em volta de cada partícula viva (rastros de fumaça, faíscas que queimam).
in particle_radius: O raio da esfera em volta de cada partícula.
out Shape: As esferas das partículas, para um Emissor.
@example TlSimNodeShapeParticles:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeGasEmitter
@tags emissor gas fumaca fogo chama combustivel calor temperatura rajada explosao
Emite fumaça, calor, combustível e chama dentro das formas ligadas, a cada passo da simulação de gás.
in Shapes: As formas de onde o gás sai.
in mode: Como o que é emitido se junta ao que já está na célula: Somar, Máximo ou Definir.
in density: Quanta fumaça por segundo.
in temperature: Quanto calor (o calor sobe e faz a fumaça subir).
in fuel: Combustível: queima onde passa da ignição do node Combustão, virando chama, calor e fumaça.
in flame: Chama emitida direto (sem combustível).
in velocity_normal: Velocidade para fora da superfície da forma.
in velocity_factor: Quanto da velocidade do próprio objeto passa para o gás (um objeto que se move arrasta a fumaça).
in velocity: Uma velocidade inicial fixa, em m/s.
in velocity_influence: Quanto as velocidades acima substituem a do gás na célula.
in surface_thickness: A espessura da casca emitida quando a forma é uma malha aberta.
in noise: Quanto a emissão varia no espaço (manchas, em vez de um bloco liso).
in noise_scale: O tamanho das manchas do ruído.
in expansion: Empurra o gás para fora ao emitir (um sopro, o início de uma explosão).
in frame_start: O primeiro quadro em que emite.
in frame_end: O último quadro (0 = até o fim).
in burst_interval: Emite em rajadas a cada tantos segundos (0 = sem parar).
in burst_duration: Quanto dura cada rajada.
out Emitter: O emissor, para uma Simulação de gás.
- Combustível com Expansão e uma rajada curta dá uma explosão.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeCombustion:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidEmitter
@tags emissor liquido agua encher fonte torneira vazao viscosidade
Põe líquido na simulação a partir das formas ligadas: enche o volume uma vez (um bloco de água que cai) ou emite sem parar (uma torneira, uma fonte).
in Shapes: As formas de onde o líquido sai.
in flow_behavior: Contínuo (emite a cada passo) ou Preencher uma vez (só no primeiro quadro).
in flow_source: Do volume da forma ou só da superfície.
in surface_distance: A espessura da casca quando a origem é a superfície.
in use_initial_velocity: Liga a velocidade inicial abaixo.
in initial_velocity: A velocidade com que o líquido sai, em m/s.
in normal_factor: Velocidade para fora da superfície da forma.
in source_factor: Quanto da velocidade do objeto passa para o líquido.
in flow_viscosity: A viscosidade deste líquido (0 = a da simulação): mel e lava saem grossos de uma fonte e água de outra.
in flow_lifetime: Quantos segundos cada partícula de líquido vive (0 = sempre).
out Emitter: O emissor, para uma Simulação de líquido.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidEmitter:Shapes; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidDrain
@tags dreno ralo saida liquido remover
Tira da simulação o líquido que entra nas formas ligadas (um ralo, a borda de uma piscina que transborda).
in Shapes: As formas que tiram o líquido.
in flow_source: Pelo volume da forma ou só pela superfície.
in surface_distance: A espessura da casca quando a origem é a superfície.
out Emitter: O dreno, ligado na entrada de emissores da Simulação de líquido.
- Uma fonte e um dreno juntos mantêm o líquido correndo sem encher o domínio.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidDrain:Shapes; TlSimNodeLiquidDrain:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeParticleEmitter
@tags emissor particulas faiscas chuva quantidade vida
Põe um sistema de partículas em cada malha ligada e o mantém com estes ajustes.
in Shapes: As malhas que emitem.
in count: Quantas partículas no total.
in frame_start: O quadro em que começam a nascer.
in frame_end: O quadro em que param de nascer.
in lifetime: Quantos quadros cada partícula vive.
in lifetime_random: Quanto a vida varia de uma partícula para outra.
in normal_factor: A velocidade para fora da superfície.
in factor_random: Uma velocidade aleatória somada.
in particle_size: O tamanho das partículas.
in size_random: Quanto o tamanho varia.
out Emitter: O emissor, para uma Simulação de partículas.
@example TlSimNodeShapeObject:Shape > TlSimNodeParticleEmitter:Shapes; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters; TlSimNodeForceWind:Force > TlSimNodeParticles:Forces

@node TlSimNodeForceNoise
@tags forca ruido turbulencia agitar campo
Um campo de força de turbulência: um vazio que agita o gás, o líquido, o terreno e as partículas em volta dele.
in strength: A força da agitação.
in size: O tamanho dos redemoinhos.
in flow: Quanto o campo leva o meio junto (como um fluxo) em vez de só acelerar.
in seed: Muda o padrão da turbulência.
out Force: A força, para a entrada Forças de uma simulação.
- A mesma força pode entrar em várias simulações.
@example TlSimNodeForceNoise:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForceWind
@tags forca vento soprar direcao campo
Uma força constante na direção Z do vazio que o node cria: gire o vazio na vista 3D para mudar a direção.
in strength: A força do vento.
in flow: Quanto o vento leva o meio junto (como uma corrente de ar).
in noise: Variação aleatória do vento (rajadas).
out Force: A força, para a entrada Forças de uma simulação.
@example TlSimNodeForceWind:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForceVortex
@tags forca vortice redemoinho tornado girar campo
Gira o que está em volta do eixo Z do vazio: tornados, redemoinhos de fumaça, água rodando num ralo.
in strength: A força do giro (negativa gira ao contrário).
in flow: Quanto o vórtice leva o meio junto.
out Force: A força, para a entrada Forças de uma simulação.
@example TlSimNodeForceVortex:Force > TlSimNodeGas:Forces; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeForcePoint
@tags forca pontual atrair repelir explosao campo
Uma força a partir do ponto do vazio: repele (força positiva) ou atrai (negativa).
in strength: A força; negativa atrai.
in falloff_power: Quanto a força cai com a distância (0 = igual em toda parte, 2 = como a gravidade).
in use_max_distance: Limita a força a uma distância.
in distance_max: A distância máxima.
out Force: A força, para a entrada Forças de uma simulação.
@example TlSimNodeForcePoint:Force > TlSimNodeParticles:Forces; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters

@node TlSimNodeForceDrag
@tags forca arrasto resistencia do ar frear campo
Freia o movimento perto do vazio, como a resistência do ar.
in damping: A parte linear do arrasto (proporcional à velocidade).
in strength: A parte quadrática (cresce com o quadrado da velocidade: freia mais o que vai rápido).
out Force: A força, para a entrada Forças de uma simulação.
@example TlSimNodeForceDrag:Force > TlSimNodeParticles:Forces; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters

@node TlSimNodeCollider
@tags colisor obstaculo bloquear recipiente flutuar adesao
As formas ligadas bloqueiam o gás, o líquido, o terreno e as partículas. Formas animadas ou deformadas por armature empurram o meio.
in Shapes: As formas que colidem.
in _friction: Quanto o meio gruda ao deslizar pela superfície.
in _thickness: Uma espessura a mais em volta da superfície.
in _adhesion: Quanto o líquido gruda e escorre devagar (e molha a superfície).
in _buoyancy: A forma é um corpo rígido que flutua: o líquido a empurra e ela empurra o líquido.
in _invert: A forma é um recipiente: o líquido fica dentro dela.
in _planar: A forma é fina (uma folha, um plano): colide pelos dois lados.
out Collider: O colisor, para a entrada Colisores de uma simulação.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeLiquid:Colliders; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters

@node TlSimNodeCombustion
@tags combustao queimar ignicao chama fumaca explosao combustivel
Como o combustível queima no gás: a temperatura de ignição, a velocidade da queima e o que ela produz.
in ignition_temperature: A temperatura a partir da qual o combustível queima.
in burn_rate: Quanto combustível queima por segundo.
in heat_release: O calor que a queima solta.
in flame_gain: Quanta chama a queima produz.
in smoke_gain: Quanta fumaça a queima produz.
in expansion: Quanto o gás se expande ao queimar (alto = explosão).
out Modifier: O modificador, para a entrada Modificadores da Simulação de gás.
@example TlSimNodeCombustion:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeDissipation
@tags dissipacao sumir esfriar fumaca chama decaimento
Quanto a fumaça, o calor, a chama e o combustível somem por segundo.
in temperature_cooling: Quanto o calor esfria por segundo.
in smoke_dissipation: Quanto a fumaça some por segundo.
in flame_dissipation: Quanto a chama some por segundo (alto = chamas curtas).
in fuel_dissipation: Quanto o combustível não queimado some.
in velocity_damping: Freia o movimento do gás.
out Modifier: O modificador, para a entrada Modificadores da Simulação de gás.
@example TlSimNodeDissipation:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeTurbulence
@tags turbulencia vorticidade ruido curl detalhe gas
O detalhe fino do gás: a vorticidade realça os redemoinhos e um ruído curl os cria onde há fumaça ou calor.
in vorticity: Realça os redemoinhos que a simulação já tem.
in noise_strength: A força do ruído.
in noise_scale: O tamanho do ruído.
in noise_speed: Quão rápido o ruído muda no tempo.
in noise_octaves: Camadas de detalhe do ruído.
in noise_mask: Quanto o ruído fica só onde há fumaça ou calor (1) ou vale em todo o domínio (0).
out Modifier: O modificador, para a entrada Modificadores da Simulação de gás.
@example TlSimNodeTurbulence:Modifier > TlSimNodeGas:Modifiers; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeWhitewater
@tags whitewater espuma respingos bolhas ondas cristas
Respingos, espuma e bolhas onde o líquido quebra: partículas brancas emitidas pelo ar preso e pelas cristas das ondas.
in ww_spray: Emite respingos (no ar).
in ww_foam: Emite espuma (na superfície).
in ww_bubbles: Emite bolhas (dentro do líquido).
in ww_trapped_air_rate: Quanto se emite onde o líquido prende ar (turbulência).
in ww_wave_crest_rate: Quanto se emite nas cristas das ondas.
in ww_lifetime_min: A vida mínima de cada partícula.
in ww_lifetime_max: A vida máxima.
in ww_max: O máximo de partículas, em milhões.
out Modifier: O modificador, para a entrada Modificadores da Simulação de líquido.
@example TlSimNodeWhitewater:Modifier > TlSimNodeLiquid:Modifiers; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquidSurface
@tags superficie malha liquido suavizar resolucao
A malha da superfície do líquido, feita a cada quadro a partir das partículas.
in mesh_on: Faz a malha (desligado: só as partículas).
in mesh_scale: A resolução da malha, em vezes a grade da simulação.
in mesh_radius: O raio de cada partícula ao montar a superfície (maior = superfície mais cheia e lisa).
in mesh_smooth: Passes de suavização da superfície.
in mesh_smooth_vertices: Passes de relaxamento dos vértices.
in mesh_dilate: Infla (positivo) ou encolhe a superfície.
out Modifier: O modificador, para a entrada Modificadores da Simulação de líquido.
@example TlSimNodeLiquidSurface:Modifier > TlSimNodeLiquid:Modifiers; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeGas
@tags simulacao gas fogo fumaca explosao dominio volume voxel
Simula fogo, fumaça e explosões num domínio: um objeto Volume que o node cria (mova e escale a caixa na vista 3D). Os emissores põem o gás, as forças e os colisores o movem, os modificadores dizem como ele queima e some.
in Emitters: Os emissores de gás.
in Forces: Os campos de força.
in Colliders: Os colisores.
in Modifiers: Combustão, Dissipação e Turbulência.
in voxel_size: O tamanho de cada célula, em metros (menor = mais detalhe e mais lento).
in max_resolution: O limite de células no lado maior.
in adaptive: A grade acompanha só onde há gás (mais rápido).
in closed_walls: Quais paredes do domínio prendem o gás.
in device: Onde simular: Automático (GPU quando há), CPU ou GPU.
in buoyancy_heat: Quanto o calor faz o gás subir.
in buoyancy_density: Quanto a fumaça pesa e desce.
in gravity_scale: Multiplica a gravidade da cena.
in wind: Um vento constante em todo o domínio.
in time_scale: Acelera ou desacelera a simulação.
in substeps: Passos por quadro (mais = mais estável com gás rápido).
in fire_color: A cor da chama no material: Natural, Quente, Explosão, Azul, Verde ou Roxo.
in smoke_color: A cor da fumaça no material.
in frame_start: O primeiro quadro simulado.
in frame_end: O último quadro simulado.
out Simulation: A simulação, para um Material ou um Exportar.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeGasEmitter:Shapes; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters; TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeLiquid
@tags simulacao liquido agua mel lava flip apic dominio viscosidade
Simula líquidos (água, mel, lava...) por FLIP/APIC dentro de uma caixa que o node cria: mova e escale o domínio na vista 3D.
in Emitters: Os emissores e drenos de líquido.
in Forces: Os campos de força.
in Colliders: Os colisores.
in Modifiers: Whitewater e Superfície do líquido.
in resolution: Células no lado maior do domínio.
in borders: Quais paredes do domínio prendem o líquido.
in use_gpu: Simula na GPU.
in flip_ratio: A mistura entre FLIP (mais vivo, respingos) e APIC (mais calmo).
in particles_per_axis: Partículas por célula em cada eixo.
in use_viscosity: Liga a viscosidade (mel, lava, pasta de dente).
in viscosity: A viscosidade em m²/s (água: 0,000001).
in surface_tension: Puxa a superfície para gotas redondas.
in time_scale: Acelera ou desacelera a simulação.
in display: O que a vista mostra: Superfície, Partículas ou Ambas.
in frame_start: O primeiro quadro simulado.
in frame_end: O último quadro simulado.
out Simulation: A simulação, para um Material ou um Exportar.
@example TlSimNodeShapePrimitive:Shape > TlSimNodeLiquidEmitter:Shapes; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters; TlSimNodeLiquid:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeTerrain
@tags terreno deformavel areia terra lama neve cascalho rastros mpm
Um terreno de areia, terra, lama ou neve que afunda, empurra e escorre onde os colisores tocam (uma criatura saindo da terra, pegadas na neve). O node cria o terreno.
in Forces: Os campos de força.
in Colliders: O que toca o terreno.
in material: Areia, Areia molhada, Terra, Lama, Neve ou Cascalho (ajusta tudo abaixo).
in mode: Partículas (o terreno se move de verdade) ou Rastros (só marca a superfície, muito mais leve).
in cell_size: O tamanho das células, em metros.
in friction_angle: O ângulo em que o material para de escorrer.
in cohesion: Quanto os grãos ficam juntos (torrões, paredes em pé).
in wetness: A umidade (escurece e deixa mais coeso).
in adhesion: Quanto o material gruda no que sai dele (lama nas pernas).
in active_depth: Até que profundidade o terreno acorda quando algo toca.
in elasticity: No modo Rastros: quanto a marca volta.
in compaction: No modo Rastros: quanto o material se compacta em vez de ir para os lados.
in frame_start: O primeiro quadro simulado.
in frame_end: O último quadro simulado.
out Simulation: A simulação, para um Material ou um Exportar.
@example TlSimNodeShapeObject:Shape > TlSimNodeCollider:Shapes; TlSimNodeCollider:Collider > TlSimNodeTerrain:Colliders; TlSimNodeTerrain:Simulation > TlSimNodeMaterial:Simulation

@node TlSimNodeParticles
@tags simulacao particulas fisica newtoniana massa arrasto gravidade
A física das partículas dos emissores ligados (milhões, na GPU).
in Emitters: Os emissores de partículas.
in Forces: Os campos de força.
in Colliders: Os colisores.
in physics_type: Nenhuma (as partículas ficam onde nascem) ou Newtoniana.
in mass: A massa de cada partícula.
in drag_factor: A resistência do ar.
in brownian_factor: Um movimento aleatório (poeira, pólen).
in damping: Freia a velocidade.
in ew.gravity: Quanto a gravidade da cena age.
in subframes: Passos extras entre os quadros (partículas rápidas colidem melhor).
out Simulation: A simulação.
@example TlSimNodeShapeObject:Shape > TlSimNodeParticleEmitter:Shapes; TlSimNodeParticleEmitter:Emitter > TlSimNodeParticles:Emitters; TlSimNodeParticles:Simulation > TlSimNodeExport:Simulation

@node TlSimNodeMaterial
@tags material shader dominio editor de shader saida
O material do domínio da simulação (gás ou líquido). Abra no Editor de shader para editar os nodes de fogo, fumaça ou água.
in Simulation: A simulação cujo domínio recebe o material.
@example TlSimNodeGas:Simulation > TlSimNodeMaterial:Simulation; TlSimNodeGasEmitter:Emitter > TlSimNodeGas:Emitters

@node TlSimNodeExport
@tags exportar openvdb vdb ply arquivos saida
Grava os quadros da simulação em arquivos para outros programas (EmberGen, LiquiGen, Houdini, Blender).
in Simulation: A simulação gravada.
in _format: OpenVDB (gás e superfície do líquido), PLY de partículas ou PLY com whitewater.
- O caminho aceita // (a pasta do .tlend) e #### (o número do quadro).
@example TlSimNodeLiquid:Simulation > TlSimNodeExport:Simulation; TlSimNodeLiquidEmitter:Emitter > TlSimNodeLiquid:Emitters

# ---------------------------------------------------------------- Multidão

@node TlCrowdNodeAgent
@tags multidao crowd agente personagem armature objeto peso variacao escala cor tempo eixo root motion
Um tipo de agente da multidão: um personagem (uma armature com as suas malhas e actions) ou um objeto qualquer (uma mala, um carrinho). Várias multidões podem usar o mesmo personagem; os agentes são feitos a partir dele, sem copiar nada na cena.
in Anim Graph: O anim graph de multidão deste tipo (estados parado / andando / correndo). Sem ele o agente fica na pose de repouso.
in weight: A parte deste tipo entre os tipos da simulação (pesos 1 e 3: um quarto e três quartos).
in radius: O raio pessoal (m): o espaço que o desvio e as paredes guardam em volta do agente.
in root_motion: Usa o root motion dos clipes (o osso raiz que anda) para mover o agente; desligado, a velocidade move e o clipe toca no lugar.
in scale_min: A menor escala sorteada.
in scale_max: A maior escala sorteada.
in speed_mult: Multiplica as velocidades do Movimento para este tipo.
in color_var: Quanto a cor de cada agente clareia ou escurece.
in hue_var: Quanto o matiz de cada agente gira (roupas de cores diferentes).
in time_offset: Até quantos segundos cada agente começa os clipes adiantado (ninguém anda em passo de marcha).
in forward: O eixo para onde o personagem olha no arquivo (padrão +X).
in up: O eixo para cima do personagem (padrão +Z).
in Materials: As Variações de material deste tipo (pele, roupa, cabelo: as cores de cada agente).
out Agent: O tipo, para a entrada Agentes de uma Simulação de multidão.
- Os clipes viram um cache de poses: cada quadro de cada clipe é deformado uma vez; a vista mistura as poses na GPU e o render usa as mesmas.
- O root motion é tirado das poses (o clipe toca no lugar) e guardado: ao repetir o ciclo o agente continua andando, sem voltar.
@example TlCrowdNodeAnimGraph:Anim Graph > TlCrowdNodeAgent:Anim Graph; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeAnimGraph
@tags multidao anim graph animgraph estados parado andando correndo blend space transicao velocidade pes deslizar
O AnimGraph de um tipo de agente: o mesmo AnimGraph do Tlender (máquina de estados, transições com condições, blend spaces, clipes aleatórios), rodado por agente. A multidão define os parâmetros speed (m/s), moving, turn (rad/s) e random (0..1, fixo por agente).
in fit_speed: A reprodução segue a velocidade real do agente (taxa = velocidade / velocidade do clipe), para os pés não deslizarem.
in rate_min: A menor taxa de reprodução ao seguir a velocidade.
in rate_max: A maior taxa de reprodução.
out Anim Graph: O grafo, para a entrada Anim graph de um Tipo de agente.
- Novo cria um grafo de locomoção com as actions do personagem achadas pelo nome (idle / walk / run, parado / andar / correr): Parado <-> Locomoção pela velocidade e um blend space 1D de andar e correr nas velocidades do root motion.
- Editar abre o grafo no editor AnimGraph (a aba Crowd já tem um).
@example TlCrowdNodeAnimGraph:Anim Graph > TlCrowdNodeAgent:Anim Graph; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeDistribute
@tags multidao distribuir espalhar area malha superficie curva caminho quantidade espacamento semente orientacao
Onde os agentes nascem: numa área retangular, na superfície de uma malha ou ao longo de uma curva (com uma largura), com um espaçamento mínimo entre eles.
in mode: Área, Superfície de malha ou Ao longo de curva.
in count: Quantos agentes.
in spacing: A menor distância entre dois agentes ao nascer (m).
in seed: Outra semente, outros lugares.
in center: O centro da área.
in size: O tamanho da área (X e Y).
in width: A largura da faixa em volta da curva.
in facing: Para onde olham ao nascer: Aleatória, Pelo movimento, Ângulo fixo ou Ao longo da curva.
in angle: O ângulo fixo (a partir de +X).
out Distribution: A distribuição, para a entrada Distribuição da simulação.
- Ninguém nasce dentro de um Repelente com Não nascer dentro.
@example TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeGround
@tags multidao chao terreno relevo raycast projetar alinhar normal degrau
O terreno: cada agente nasce e anda sobre a malha escolhida, seguindo o relevo (um raio para baixo a cada passo).
in align: Quanto o agente inclina com a normal do chão (0: sempre em pé).
in offset: Uma altura somada.
in step: O degrau mais alto que o agente sobe de uma vez.
out Ground: O chão, para a entrada Chão da simulação.
@example TlCrowdNodeGround:Ground > TlCrowdNodeSimulation:Ground; TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution

@node TlCrowdNodeMove
@tags multidao movimento direcao alvo caminho vagar velocidade correr aceleracao giro chegada
Para onde os agentes andam e a que velocidade: numa direção, até um alvo (qualquer objeto, mesmo animado), ao longo de um caminho (uma curva, cada agente na sua faixa) ou vagando.
in mode: Direção, Alvo, Caminho ou Vagar.
in direction: A direção (modo Direção).
in speed: A velocidade de andar (m/s).
in speed_var: A variação da velocidade entre os agentes.
in run_share: A parte dos agentes que corre.
in run_speed: A velocidade de quem corre.
in accel: A aceleração (frear é duas vezes mais rápido).
in turn: Quanto o agente gira por segundo.
in arrive: A distância em que desacelera e para (alvo, fim do caminho).
in wander: Um desvio suave e aleatório do rumo.
out Behavior: O comportamento, para a entrada Comportamentos da simulação.
- A velocidade vai para o parâmetro speed do anim graph: parado, andando e correndo trocam sozinhos.
@example TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

@node TlCrowdNodeAvoid
@tags multidao desviar colisao vizinhos antecipacao separacao rvo orca
Os agentes antecipam o encontro com os vizinhos (o tempo até a colisão) e desviam antes, mantendo uma distância.
in neighbor_dist: Até onde cada agente olha os vizinhos.
in horizon: Com quantos segundos de antecedência reage.
in strength: A força do desvio.
in separation: O empurrão entre agentes que quase se tocam.
in max_neighbors: Quantos vizinhos cada agente considera.
in method: ORCA (RVO2: cada agente escolhe a velocidade mais perto da que quer fora dos obstáculos de velocidade dos vizinhos, por programação linear; o padrão) ou Forças preditivas (o desvio da 0.10).
out Behavior: O comportamento.
@example TlCrowdNodeAvoid:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeRepeller
@tags multidao repelente evitar fonte obstaculo zona proibida nascer esfera caixa
Um objeto onde nenhum agente nasce e de onde todos desviam ao andar ou correr (uma fonte, um palco, uma área isolada). O objeto pode estar animado.
in shape: Esfera (o raio) ou Caixa (o tamanho e a rotação do objeto).
in radius: O raio da esfera (0: o tamanho do objeto).
in margin: A distância em que o desvio começa.
in strength: A força do desvio.
in no_spawn: Nenhum agente nasce dentro.
in steer: Os agentes desviam e nunca entram.
out Behavior: O comportamento.
@example TlCrowdNodeRepeller:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeObstacles
@tags multidao paredes obstaculos raios raycast muro predio colisao deslizar
Paredes e obstáculos: cada agente lança raios à frente na cena (as malhas de uma coleção, ou todas as visíveis menos o chão, os agentes e os repelentes), desvia antes e, se ainda bater, desliza pela parede sem atravessar.
in look_ahead: Até onde os raios olham (m).
in margin: A distância que guarda da parede.
in strength: A força do desvio.
in height: A altura dos raios acima dos pés (rampas e degraus abaixo dela não contam).
out Behavior: O comportamento.
@example TlCrowdNodeObstacles:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeSimulation
@tags multidao simulacao crowd agentes cache bake intervalo subpassos viewport render
Uma multidão: os tipos de agente, onde nascem, o chão e os comportamentos. Ela é simulada quadro a quadro com a linha do tempo (cache em memória, a barra da linha do tempo), salta para qualquer quadro e é desenhada na viewport e renderizada nos path tracers e no Tempo real.
in Agents: Os tipos de agente (vários).
in Distribution: Onde nascem.
in Ground: O terreno.
in Behaviors: Movimento, Desviar dos outros, Repelentes, Paredes e obstáculos (vários).
in start: O primeiro quadro (os agentes nascem nele).
in end: O último quadro simulado.
in substeps: Passos por quadro (multidões rápidas e densas).
in seed: A semente da multidão.
in show_viewport: Mostra na viewport.
in show_render: Mostra no render.
in display: A parte dos agentes desenhada na viewport (cenas enormes).
in lod1: A partir desta distância da vista, a malha mais leve (LOD 1).
in lod2: A partir desta, a ainda mais leve (LOD 2).
in impostors: Os agentes longe como impostores: um cartão com o personagem visto de 16 ângulos, no quadro do clipe.
in impostor_dist: A partir desta distância, impostores.
in disk: O bake vai para arquivos na pasta do node ('//': a pasta do .tlend); ao abrir, a multidão é lida deles sem simular. Liberar apaga os arquivos.
- Bake guarda todos os quadros e trava a multidão até Liberar; Limpar começa de novo.
@example TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents; TlCrowdNodeDistribute:Distribution > TlCrowdNodeSimulation:Distribution; TlCrowdNodeMove:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavmesh
@tags multidao navmesh navegacao campo de fluxo flow field caminho labirinto parede relevo rampa degrau inclinacao alvo
O chão andável da multidão como uma grade (a navmesh): em cada célula a altura do Chão e a inclinação, bloqueada onde é íngreme demais, onde uma parede sobe entre um degrau e a Altura livre, nos repelentes e nas regiões proibidas. Cada alvo ganha um campo de fluxo: o custo de andar de qualquer célula até ele (o relevo, as regiões e a proximidade das paredes contam) e uma direção por célula, reta até o alvo onde ele está à vista. Os agentes seguem o campo e chegam contornando paredes, labirintos e morros, subindo rampas.
in cell: O tamanho de uma célula (m). Menor: passagens mais estreitas, mais memória e tempo.
in agent_radius: O raio dos agentes: passagens mais estreitas que ele custam muito (só passam se não houver outro caminho).
in slope: A inclinação máxima andável do chão.
in step: O degrau mais alto entre duas células vizinhas.
in height: A altura livre: uma parede abaixo dela (acima de um degrau) bloqueia a célula.
in choice: Qual alvo cada agente escolhe: O mais perto (pelo custo do caminho, dividido pelo peso do alvo) ou Sorteado pelo peso.
in wall_cost: Quanto mais custa andar perto das paredes (os agentes andam pelo meio).
in wall_dist: Até que distância das paredes o custo vale.
in padding: A margem em volta da área do chão (ou da distribuição e dos alvos).
in repellers: Os repelentes também bloqueiam a navmesh.
in show: Mostra a navmesh na viewport (verde andável, laranja apertado ou caro, vermelho as paredes, azul os alvos).
in show_flow: Mostra as setas do fluxo de cada alvo.
out Behavior: O comportamento, para Comportamentos da simulação.
- Com um Movimento no modo Alvo, o alvo do Movimento é o primeiro alvo da navmesh; os Alvos de navegação somam outros.
- Com a navmesh, as paredes que ela conhece também empurram os agentes (o node Paredes e obstáculos continua valendo).
@example TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavGoal:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavGoal
@tags multidao alvo navegacao destino regiao chegar vagar peso navmesh
Um destino dos agentes pela navmesh: um objeto (o seu ponto, com um raio) ou uma malha (com Raio 0: a área dela vista de cima). Vários alvos dividem a multidão pelo peso ou pela distância (o node Navmesh escolhe). Um alvo animado é seguido: o seu campo de fluxo é refeito quando ele muda de célula.
in weight: O peso do alvo: mais agentes vão para ele.
in radius: O raio de chegada (m); 0 com uma malha: a área da malha.
in arrive: O que fazem ao chegar: Parar, ou Vagar por ali (sem sair da área).
out Behavior: O comportamento, para Comportamentos da simulação.
- Sem node Movimento, os agentes andam até os alvos com a velocidade padrão do Movimento.
@example TlCrowdNodeNavGoal:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeNavRegion
@tags multidao regiao navegacao custo proibida gramado area evitar navmesh
Uma área do chão (uma malha vista de cima, como um plano, ou a caixa de um empty) que os agentes evitam: Custo maior multiplica o custo de atravessá-la (eles dão a volta se compensar), Proibida bloqueia (ninguém entra nem nasce nela).
in mode: Custo maior ou Proibida.
in cost: Quantas vezes mais custa atravessar.
out Behavior: O comportamento, para Comportamentos da simulação.
@example TlCrowdNodeNavRegion:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeFootIK
@tags multidao ik pes pe chao degrau rampa inclinado quadril pernas plantar terreno
Os pés dos personagens plantados no chão: a simulação acha o chão sob cada pé, e as pernas (as cadeias coxa, canela e pé achadas na armature) são resolvidas por IK de dois ossos até ele; o quadril desce até o pé mais baixo e o pé apoiado inclina com o chão. Vale na viewport (até a distância), no render e na exportação.
in weight: Quanto do IK é aplicado.
in pelvis: O quanto o quadril pode descer (m).
in align: Quanto o pé apoiado inclina com o chão.
in lift: O quanto um pé pode subir (m).
in distance: Até que distância da vista o IK é feito na viewport (mais longe, as pernas como na animação).
out Behavior: O comportamento, para Comportamentos da simulação.
@example TlCrowdNodeFootIK:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeGround:Ground > TlCrowdNodeSimulation:Ground

@node TlCrowdNodeFlee
@tags multidao fugir perigo fogo fumaca agua onda liquido temperatura nivel navmesh correr panico simulacao
A multidão foge do fogo e da água das simulações da cena. A cada quadro o node lê a temperatura dos domínios de fogo e fumaça e o nível dos domínios de líquido e monta um mapa de perigo no chão. Com uma Navmesh, o perigo vira custo e os caminhos contornam o fogo; perto do perigo, o agente corre para longe dele e, depois que ele fica para trás, volta ao que estava fazendo. Funciona também numa multidão parada, sem node de Movimento.
in fire: Fugir do fogo e da fumaça quente (domínios de Fogo e fumaça).
in temperature: A temperatura do gás a partir da qual ele é perigoso (1 é uma chama).
in water: Fugir da água (domínios de Líquido).
in depth: A profundidade da água sobre o chão a partir da qual ela é perigosa (m).
in distance: De quantos metros o perigo é visto.
in sense: Quão cedo o agente reage: 1 reage assim que vê o perigo, 0 só quando está nele.
in speed: A velocidade da corrida ao fugir (m/s).
in calm: Por quantos segundos ele continua correndo depois que o perigo fica para trás.
in cost: Quanto o perigo encarece o caminho na navmesh (0: os caminhos não mudam).
out Behavior: O comportamento, para Comportamentos da simulação.
@example TlCrowdNodeFlee:Behavior > TlCrowdNodeSimulation:Behaviors; TlCrowdNodeNavmesh:Behavior > TlCrowdNodeSimulation:Behaviors

@node TlCrowdNodeMatVar
@tags multidao variacao material cor pele roupa cabelo paleta matiz saturacao valor semente aleatorio
As cores de um material variando por agente, iguais na viewport, nos path tracers (CPU e GPU) e no Tempo real: tons de pele, cores de cabelo, uma paleta ou uma variação de matiz, saturação e valor. A cor de cada agente vem da semente dele; o material continua o mesmo (uma textura é tingida).
in mode: Matiz, saturação e valor; Tons de pele; Cores de cabelo; ou Paleta.
in hue: Quanto o matiz varia (1: o círculo inteiro).
in saturation: Quanto a saturação varia.
in value: Quanto o valor (claro / escuro) varia.
in mix: Quanto a cor da paleta (pele, cabelo, paleta) substitui a do material.
in seed: Outra semente, outras cores.
in count: Quantas cores da paleta.
in color1: Uma cor da paleta.
in color2: Uma cor da paleta.
in color3: Uma cor da paleta.
in color4: Uma cor da paleta.
out Variation: A variação, para a entrada Variações de material de um Tipo de agente.
- Sem material escolhido, a variação vale para todos os materiais do tipo que não têm uma variação própria.
@example TlCrowdNodeMatVar:Variation > TlCrowdNodeAgent:Materials; TlCrowdNodeAgent:Agent > TlCrowdNodeSimulation:Agents

# ---------------------------------------------------------------- Geometria (Geometry Nodes)
@node Geo.NodeGroupInput
@tags geometria geometry nodes entrada grupo modificador malha
A geometria que chega ao modificador Geometry Nodes: a malha do objeto depois dos modificadores de cima da pilha. É o começo de toda árvore de geometria.
out Geometry: A geometria de entrada, para os nodes que a mudam ou direto para a Saída do grupo.
- Um grupo novo (Novo no modificador ou no editor Nodes de geometria) já vem com a Entrada ligada à Saída: a malha passa como veio.
@example Geo.NodeGroupInput:Geometry > Geo.NodeGroupOutput:Geometry

@node Geo.NodeGroupOutput
@tags geometria geometry nodes saida grupo modificador resultado
O que o modificador Geometry Nodes devolve: a geometria ligada aqui vira a malha avaliada do objeto (o que a viewport, o render e os exportadores veem).
in Geometry: A geometria final.
- Sem nada ligado, o resultado é uma malha vazia, como no Blender.
@example Geo.NodeGroupInput:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeViewer
@tags geometria visualizador viewer previa preview planilha spreadsheet depurar
Mostra a geometria ligada nele na viewport e na Planilha no lugar do resultado do modificador, para ver o que um node do meio da árvore faz. Ctrl+Shift+clique num node liga a primeira saída de geometria dele no Visualizador (e cria um, se a árvore não tiver); Ctrl+Shift+clique no próprio Visualizador liga e desliga.
in Geometry: A geometria mostrada.
prop Mostrar na viewport: Desligado, a viewport volta a mostrar a Saída do grupo.
- O render (F12) sempre usa a Saída do grupo.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > GeometryNodeViewer:Geometry

@node GeometryNodeTransform
@tags geometria transformar mover girar escalar translacao rotacao escala
Move, gira e escala a geometria inteira: os pontos da malha, das curvas e da nuvem de pontos, as transformações das instâncias e a caixa dos volumes. A ordem é a do Blender: escala, depois rotação (Euler XYZ), depois translação.
in Geometry: A geometria.
in Translation: Quanto mover (m).
in Rotation: A rotação em graus (X, Y, Z).
in Scale: A escala em cada eixo.
out Geometry: A geometria transformada.
- Com os valores parados (0, 0, 1) a geometria passa como veio, sem cópia.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeJoinGeometry
@tags geometria juntar unir join combinar
Junta numa só as geometrias ligadas na entrada, na ordem em que as ligações foram feitas: as malhas viram uma malha, as curvas, os pontos, as instâncias e os volumes se somam. Um atributo que falta numa parte fica zero nela.
in Geometry: As geometrias (várias ligações).
out Geometry: A geometria junta.
@example Geo.NodeGroupInput:Geometry > GeometryNodeTransform:Geometry; GeometryNodeTransform:Geometry > GeometryNodeJoinGeometry:Geometry

@node GeometryNodeInputPosition
@tags geometria campo posicao position ponto
Um campo: a posição de cada elemento da geometria que o lê — dos pontos; das arestas, das faces e das splines, o centro (a média dos pontos); das instâncias, a origem.
out Position: A posição de cada elemento.
@example GeometryNodeInputPosition:Position > GeometryNodeSetPosition:Position; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputIndex
@tags geometria campo indice index numero
Um campo: o número de cada elemento no seu domínio, a partir de zero (0, 1, 2...).
out Index: O índice.
@example GeometryNodeInputIndex:Index > GeometryNodeStoreNamedAttribute:Value; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputNormal
@tags geometria campo normal direcao superficie
Um campo: a normal de cada elemento — das faces; dos vértices, a média das faces em volta pesada pelo ângulo do canto; das arestas e dos cantos, a média dos vértices. Fora de uma malha: +Z.
out Normal: A normal (comprimento 1).
@example GeometryNodeInputNormal:Normal > GeometryNodeSetPosition:Offset; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInputNamedAttribute
@tags geometria campo atributo nome ler named attribute
Um campo: lê um atributo da geometria pelo nome, no domínio de quem pede (um atributo de face lido nos pontos vira a média das faces). Sem o atributo, zero e Existe falso.
prop Tipo de dado: Float, Inteiro, Booleano, Vetor ou Cor.
out Attribute: O valor (Float, Inteiro, Booleano).
out Attribute_001: O valor (Vetor, Cor).
out Exists: Verdadeiro (1) quando a geometria tem o atributo.
- O nome vai no campo de texto do node.
@example GeometryNodeInputNamedAttribute:Attribute > GeometryNodeStoreNamedAttribute:Value; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSetPosition
@tags geometria definir posicao set position mover deslocar campo
Muda a posição dos pontos (da malha, das curvas, da nuvem de pontos) e das origens das instâncias: cada elemento selecionado vai para Posição mais Deslocamento, os dois avaliados por elemento.
in Geometry: A geometria.
in Selection: Quais elementos mudam (um campo; 1 todos).
in Position: A nova posição (um campo); sem ligação, a posição atual.
in Offset: Somado à posição (um campo).
out Geometry: A geometria com os pontos movidos.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSetPosition:Geometry; GeometryNodeSetPosition:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeStoreNamedAttribute
@tags geometria guardar atributo nome store named attribute campo salvar
Guarda um campo como atributo da geometria: avaliado no domínio escolhido, com o nome e o tipo escolhidos, em cada componente que tem aquele domínio. Onde a Seleção é falsa o valor antigo fica (ou zero).
prop Tipo de dado: Float, Inteiro, Booleano, Vetor ou Cor.
prop Domínio: Ponto, Aresta, Face, Canto da face, Spline ou Instância.
in Geometry: A geometria.
in Selection: Onde guardar (um campo; 1 em todos).
in Value: O valor (Float, Inteiro, Booleano).
in Value_001: O valor (Vetor, Cor).
out Geometry: A geometria com o atributo.
- Os atributos de ponto, canto e face chegam à malha do objeto: o node Atributo dos materiais lê pelo nome.
@example Geo.NodeGroupInput:Geometry > GeometryNodeStoreNamedAttribute:Geometry; GeometryNodeStoreNamedAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node TlenderGeometryNodeWrangle
@tags geometria wrangle expressao codigo script por elemento ponto atributo ruido
Roda uma expressão curta em cada elemento do domínio escolhido, compilada antes de rodar e espalhada por todos os núcleos. Lê e escreve a posição (@P) e atributos (@nome); lê a normal (@N), o número do elemento (@index), quantos são (@count) e as entradas A, B e V. Exemplo: @P.z += noise(@P * 4) - 0.5 move cada ponto pelo ruído.
prop Domínio: Ponto, Aresta, Face, Canto da face, Spline ou Instância (@P só se escreve em Ponto e Instância).
in Geometry: A geometria.
in Selection: Quais elementos mudam (um campo; 1 todos).
in A: Um número (um campo) que a expressão lê como A.
in B: Um número (um campo) que a expressão lê como B.
in V: Um vetor (um campo) que a expressão lê como V.
out Geometry: A geometria com os pontos e atributos mudados.
- Comandos separados por ponto e vírgula: variável = valor, @atributo = valor, e também += -= *= /= e um componente (.x .y .z ou .r .g .b).
- Números e vetores: vec(x, y, z) faz um vetor; um número junto de um vetor vale nos três componentes. Comparações, && || ! e o ternário (c ? a : b) dão 1 ou 0.
- Funções: sin, cos, tan, asin, acos, atan, atan2, sqrt, abs, sign, floor, ceil, fract, exp, log, pow, min, max, clamp, mix, length, normalize, dot, cross, distance, vec, noise (a Textura de ruído, Fator), vnoise (a Cor dela como vetor) e rand (um número entre 0 e 1 a partir de um número ou vetor). PI é a constante.
- Um atributo novo é Float ou Vetor pelo primeiro valor que recebe; um que já existe guarda o tipo. Erros dizem a coluna e deixam a malha passar.
- Não existe no Blender: num arquivo .blend ele aparece no relatório de nodes não suportados.
@example Geo.NodeGroupInput:Geometry > TlenderGeometryNodeWrangle:Geometry; TlenderGeometryNodeWrangle:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeInstanceOnPoints
@tags geometria instancia instanciar pontos instance on points copiar espalhar
Põe uma instância da geometria Instância em cada ponto selecionado (pontos da malha, da nuvem e das curvas), com a rotação e a escala de cada ponto. A saída tem só as instâncias; os atributos dos pontos passam para elas.
in Points: Os pontos onde as instâncias ficam.
in Selection: Quais pontos ganham uma instância (um campo; 1 todos).
in Instance: A geometria instanciada (compartilhada, não copiada).
in Rotation: A rotação de cada instância (Euler XYZ, um campo).
in Scale: A escala de cada instância (um campo).
out Instances: As instâncias.
@example GeometryNodeMeshLine:Mesh > GeometryNodeInstanceOnPoints:Points; GeometryNodeInstanceOnPoints:Instances > Geo.NodeGroupOutput:Geometry

@node GeometryNodeDistributePointsOnFaces
@tags geometria distribuir pontos faces scatter espalhar aleatorio densidade semente
Espalha pontos ao acaso sobre as faces selecionadas da malha: em média Densidade pontos por metro quadrado, cada triângulo com a sua sequência aleatória pela Semente. A mesma semente dá os mesmos pontos.
prop Método: Aleatório (o Poisson Disk ainda não).
in Mesh: A malha.
in Selection: Em quais faces (um campo; 1 todas).
in Density: Pontos por metro quadrado.
in Seed: Muda os lugares sorteados.
out Points: A nuvem de pontos.
out Normal: A normal da face de cada ponto (um campo).
out Rotation: A rotação que leva +Z à normal (um campo, Euler XYZ).
- Os pontos não são os mesmos do Blender (outro sorteio); a quantidade média é a mesma.
@example GeometryNodeMeshGrid:Mesh > GeometryNodeDistributePointsOnFaces:Mesh; GeometryNodeDistributePointsOnFaces:Points > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshGrid
@tags geometria malha primitiva grade grid plano
Uma grade plana de quadriláteros no plano XY, centrada na origem.
in Size X: A largura.
in Size Y: O comprimento.
in Vertices X: Vértices ao longo de X.
in Vertices Y: Vértices ao longo de Y.
out Mesh: A grade.
@example GeometryNodeMeshGrid:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCube
@tags geometria malha primitiva cubo caixa box
Uma caixa centrada na origem, com quantos vértices se queira em cada lado.
in Size: O tamanho em X, Y e Z.
in Vertices X: Vértices ao longo de X.
in Vertices Y: Vértices ao longo de Y.
in Vertices Z: Vértices ao longo de Z.
out Mesh: A caixa.
@example GeometryNodeMeshCube:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshUVSphere
@tags geometria malha primitiva esfera uv sphere
Uma esfera de segmentos (em volta) e anéis (de polo a polo).
in Segments: As divisões em volta.
in Rings: As divisões de polo a polo.
in Radius: O raio.
out Mesh: A esfera.
@example GeometryNodeMeshUVSphere:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshIcoSphere
@tags geometria malha primitiva icoesfera ico sphere triangulos
Uma esfera de triângulos iguais: Subdivisões 1 é o icosaedro (com os polos no eixo Z, como o do Blender); cada nível divide os triângulos em quatro.
in Radius: O raio.
in Subdivisions: 1 o icosaedro; cada nível a mais divide cada triângulo em quatro.
out Mesh: A esfera.
@example GeometryNodeMeshIcoSphere:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCylinder
@tags geometria malha primitiva cilindro cylinder
Um cilindro em pé no eixo Z, centrado na origem.
prop Tipo de tampa: Nenhum, N-gono (uma face) ou Leque de triângulos (um vértice no centro).
in Vertices: Vértices em volta.
in Side Segments: Anéis de faces no lado.
in Radius: O raio.
in Depth: A altura.
out Mesh: O cilindro.
@example GeometryNodeMeshCylinder:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCone
@tags geometria malha primitiva cone tronco cone
Um cone em pé no eixo Z com a base em z = 0 (como o do Blender): com o Raio do topo zero, uma ponta; maior que zero, um tronco.
prop Tipo de tampa: Nenhum, N-gono (uma face) ou Leque de triângulos (um vértice no centro).
in Vertices: Vértices em volta.
in Side Segments: Anéis de faces no lado.
in Radius Top: O raio em cima (0: a ponta).
in Radius Bottom: O raio embaixo.
in Depth: A altura.
out Mesh: O cone.
@example GeometryNodeMeshCone:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshLine
@tags geometria malha primitiva linha line vertices arestas
Vértices em linha ligados por arestas: o primeiro no Início, cada um o Deslocamento depois do anterior.
in Count: Quantos vértices.
in Start Location: Onde fica o primeiro.
in Offset: A distância de um ao seguinte.
out Mesh: A linha.
@example GeometryNodeMeshLine:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshCircle
@tags geometria malha primitiva circulo circle anel
Um anel de vértices no plano XY.
prop Tipo de tampa: Nenhum, N-gono (uma face) ou Leque de triângulos (um vértice no centro).
in Vertices: Vértices em volta.
in Radius: O raio.
out Mesh: O círculo.
@example GeometryNodeMeshCircle:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurvePrimitiveLine
@tags geometria curva primitiva linha reta line
Uma curva reta de dois pontos, do Início ao Fim.
in Start: O primeiro ponto.
in End: O último ponto.
out Curve: A curva.
@example GeometryNodeCurvePrimitiveLine:Curve > GeometryNodeCurveToMesh:Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurvePrimitiveCircle
@tags geometria curva primitiva circulo circle fechada perfil
Uma curva fechada em círculo no plano XY (bom perfil para Curva para malha).
in Resolution: Quantos pontos.
in Radius: O raio.
out Curve: A curva.
@example GeometryNodeCurvePrimitiveCircle:Curve > GeometryNodeCurveToMesh:Profile Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCurveToMesh
@tags geometria curva malha varrer sweep perfil tubo curve to mesh
Varre a Curva de perfil ao longo de cada curva e faz uma malha: o X do perfil vai na normal da curva, o Y na binormal (a normal levada de ponto a ponto sem torcer). Sem perfil, a malha são as arestas da curva.
in Curve: As curvas que o perfil percorre.
in Profile Curve: A seção (cada curva dela vira um tubo).
in Scale: A escala do perfil em cada ponto (um campo).
in Fill Caps: Fecha as pontas de uma curva aberta quando o perfil é fechado.
out Mesh: A malha.
@example GeometryNodeCurvePrimitiveCircle:Curve > GeometryNodeCurveToMesh:Curve; GeometryNodeCurveToMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeExtrudeMesh
@tags geometria malha extrudar extrude faces arestas vertices
Extruda os vértices, as arestas ou as faces selecionados pelo Deslocamento (sem ligação, a normal) vezes a Escala do deslocamento. Faces: uma a uma (Individual) ou como regiões (as bordas ganham lados; os vértices de dentro só se movem).
prop Modo: Vértices (uma aresta nova cada), Arestas (um quadrilátero cada) ou Faces.
in Mesh: A malha.
in Selection: O que extrudar (um campo no domínio do modo).
in Offset: Para onde (um campo; sem ligação, a normal).
in Offset Scale: Quanto (multiplica o Deslocamento; um campo).
in Individual: Cada face sozinha em vez de regiões.
out Mesh: A malha extrudada.
out Top: As faces de cima (um campo de face; modo Faces).
out Side: As faces dos lados (um campo de face; modo Faces).
@example Geo.NodeGroupInput:Geometry > GeometryNodeExtrudeMesh:Mesh; GeometryNodeExtrudeMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSubdivideMesh
@tags geometria malha subdividir subdivide dividir faces
Divide cada face em quadriláteros (uma vez por nível) sem suavizar: a forma fica a mesma.
in Mesh: A malha.
in Level: Quantas vezes.
out Mesh: A malha subdividida.
- Os atributos não passam pela subdivisão ainda.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSubdivideMesh:Mesh; GeometryNodeSubdivideMesh:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSubdivisionSurface
@tags geometria malha subdivisao suavizar catmull clark subsurf
Subdivide e suaviza (Catmull-Clark), como o modificador Subdivision Surface, com a superfície limite.
in Mesh: A malha.
in Level: Quantas vezes.
out Mesh: A malha suavizada.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSubdivisionSurface:Mesh; GeometryNodeSubdivisionSurface:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeMeshBoolean
@tags geometria malha booleano boolean uniao diferenca intersecao cortar
Interseção, união ou diferença de malhas fechadas, com o solucionador exato do modificador Booleano.
prop Operação: Interseção, União ou Diferença (a Malha 1 menos as outras).
in Mesh 1: A primeira malha.
in Mesh 2: As outras (várias ligações juntas).
out Mesh: O resultado.
@example GeometryNodeMeshCube:Mesh > GeometryNodeMeshBoolean:Mesh 1; GeometryNodeMeshBoolean:Mesh > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSwitch
@tags geometria chave switch escolher condicao se
Passa adiante a entrada Verdadeiro quando a Chave está ligada, senão a Falso. De números e vetores aceita campos (escolhe por elemento); de geometria, só a escolhida é avaliada.
prop Tipo: Float, Vetor ou Geometria.
in Switch: A chave (um campo para números e vetores).
in False: O número com a chave desligada.
in True: O número com a chave ligada.
in False_001: O vetor com a chave desligada.
in True_001: O vetor com a chave ligada.
in False_002: A geometria com a chave desligada.
in True_002: A geometria com a chave ligada.
out Output: O número escolhido.
out Output_001: O vetor escolhido.
out Output_002: A geometria escolhida.
@example GeometryNodeSwitch:Output_002 > Geo.NodeGroupOutput:Geometry

@node GeometryNodeCaptureAttribute
@tags geometria capturar atributo capture guardar campo
Avalia um campo na geometria (no domínio escolhido) e guarda o valor nela: a saída Atributo lê esse valor mesmo depois que a geometria mudar (uma normal capturada antes de mover os pontos continua a de antes).
prop Tipo de dado: Float ou Vetor.
prop Domínio: Onde avaliar e guardar: Ponto, Aresta, Face, Canto da face, Spline ou Instância.
in Geometry: A geometria.
in Value: O campo (Float).
in Value_001: O campo (Vetor).
out Geometry: A geometria com o valor guardado.
out Attribute: O valor guardado (Float).
out Attribute_001: O valor guardado (Vetor).
@example Geo.NodeGroupInput:Geometry > GeometryNodeCaptureAttribute:Geometry; GeometryNodeCaptureAttribute:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeRealizeInstances
@tags geometria realizar instancias realize copias reais
Troca as instâncias por cópias de verdade das geometrias delas (movidas pela transformação de cada uma), juntadas com o resto da geometria.
in Geometry: A geometria com instâncias.
out Geometry: A geometria sem instâncias.
- Os atributos das instâncias ainda não passam para as cópias.
@example GeometryNodeInstanceOnPoints:Instances > GeometryNodeRealizeInstances:Geometry; GeometryNodeRealizeInstances:Geometry > Geo.NodeGroupOutput:Geometry

@node GeometryNodeRepeatInput
@tags geometria repeticao repeat zona loop laco iteracao
Começo de uma zona de repetição (vem com a Saída da repetição, ligadas como um par): os nodes entre as duas rodam Iterações vezes, e a geometria de cada volta entra na seguinte.
in Iterations: Quantas voltas (0: a geometria passa).
in Item_0: A geometria da primeira volta.
out Iteration: O número da volta, a partir de 0.
out Item_0: A geometria desta volta.
@example Geo.NodeGroupInput:Geometry > GeometryNodeRepeatInput:Item_0

@node GeometryNodeRepeatOutput
@tags geometria repeticao repeat zona loop saida
Fim de uma zona de repetição: recebe a geometria de cada volta e, depois da última, a passa adiante.
in Item_0: A geometria ao fim da volta.
out Item_0: A geometria depois de todas as voltas.
@example GeometryNodeRepeatOutput:Item_0 > Geo.NodeGroupOutput:Geometry

@node GeometryNodeSimulationInput
@tags geometria simulacao simulation zona quadro tempo estado
Começo de uma zona de simulação (vem com a Saída da simulação): no primeiro quadro da cena a geometria que entra; nos seguintes, a que a zona deu no quadro anterior. Os quadros calculados ficam guardados (aba Simulação, Simulações da cena; Limpar caches recomeça).
in Item_0: A geometria do primeiro quadro.
out Delta Time: O tempo desde o quadro anterior em segundos (0 no primeiro).
out Item_0: O estado do quadro anterior.
- Mudar a árvore recomeça do primeiro quadro; um salto para a frente calcula os quadros do meio.
@example Geo.NodeGroupInput:Geometry > GeometryNodeSimulationInput:Item_0

@node GeometryNodeSimulationOutput
@tags geometria simulacao simulation zona saida estado pular
Fim de uma zona de simulação: o estado deste quadro, guardado para o próximo.
in Skip: Ligado: o estado fica como estava (a zona não roda).
in Item_0: O novo estado.
out Item_0: O estado deste quadro.
@example GeometryNodeSimulationOutput:Item_0 > Geo.NodeGroupOutput:Geometry
