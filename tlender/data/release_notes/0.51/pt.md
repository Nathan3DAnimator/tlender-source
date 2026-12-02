# Tlender 0.51
@date 2026-12-01
@summary Grease Pencil para desenhar e animar em 2D, muito mais ferramentas para IA pelo MCP, grupos de nós e Pointiness, e correções de travamentos.

Estas são as notas da versão 0.51, com o que mudou desde a 0.50.

## Atenção: formato de arquivo novo {#formato}
@kind melhoria
> Os arquivos .tlend salvos nesta versão usam o formato 108. Versões anteriores do Tlender (como a 0.50 e a 0.48) não
abrem esses arquivos: avisam que são de uma versão mais nova. Isso pesa principalmente nas cenas com Grease Pencil ou
grupos de nós, que as versões anteriores não têm. Os arquivos antigos continuam abrindo normalmente nesta versão. Se
você ainda usa uma versão anterior em outro computador, guarde uma cópia antes de salvar.

## Grease Pencil: desenhar e animar em 2D {#grease-pencil}
@kind novo
Em **Adicionar > Grease Pencil > Em branco**, na **aba 2D Animation** (ao lado de Animation: **Criar projeto 2D** monta
na cena atual câmera de frente, fundo branco, camadas e materiais, como o 2D Animation do Blender) ou com **Animação 2D**
na tela de abertura, dá para desenhar direto na cena.
- **Modo Desenho** com lápis sensível à pressão, estabilizador e suavização, e borracha por ponto, por traço ou em
  caixa (**B**). A ponta de borracha da caneta apaga.
- **Camadas** com opacidade, ocultar e travar, e **onion skin** para ver os quadros vizinhos.
- **Quadros-chave** na Linha do tempo e no Dope Sheet: duplicar (Shift+D), copiar e colar.
- **Balde de preenchimento**, com a opção de fechar vãos.
- **Formas**: retângulo, círculo, linha, polilinha, arco e curva.
- **Modo Edição** por traço: selecionar, mover, girar e escalar (G, R, S), excluir, duplicar e trocar o material.
- **Interpolar** entre duas chaves (Ctrl+E) ou em sequência (Ctrl+Shift+E).
- O desenho aparece no render (**F12** e `--render`), por cima da cena, em todos os motores.
- No celular e no toque, a barra de toque ganhou as ferramentas do Grease Pencil: desenhar, apagar, preencher,
  formas, caixa e interpolar.

## Mais ferramentas para IA (MCP) {#mcp}
@kind novo
Uma IA conectada pelo MCP (Preferências > IA) agora consegue fazer muito mais sozinha:
- **Modelagem**: criar malhas por vértices e faces, selecionar e operar na malha (extrudar, inset, bevel, loop cut,
  subdividir, mesclar por distância, bisect, triangular e outras), desdobrar UVs, duplicar, juntar e separar objetos, esculpir
  por pontos, pintar textura, aplicar decalques e medir e testar superfícies.
- **Rig e animação**: criar ossos, ligar a malha com pesos automáticos, ajustar pesos, posar, criar e editar chaves,
  shape keys, restrições (incluindo IK), drivers e propriedades personalizadas.
- **Shading**: ler e gravar os valores dos nós, editar o World e o céu, criar imagens dentro do arquivo e assar mapas.
- **Render**: a IA pode renderizar pela câmera da cena ou de outro ângulo, num quadro escolhido, numa região e com
  resolução e denoise próprios, para conferir o próprio trabalho.
- **Weighted Normal** pela IA, para deixar as normais de objetos chanfrados certas.

## Grupos de nós e Pointiness {#nos}
@kind novo
- **Grupos de nós** de shader: um grupo pode ser usado em vários materiais e no World, e é salvo no arquivo. Por
  enquanto eles são criados e editados pela IA (MCP); ainda não há editor visual para eles.
- O nó **Geometria** ganhou a saída **Pointiness** (como no Cycles), útil para desgaste nas quinas, em todos os
  motores de render e na Prévia de material.

## Correções {#correcoes}
@kind correcao
- O Tlender podia fechar sozinho ao reconstruir a vista **Renderizada** (o crash da 0.50 Beta).
- **Desfazer mais seguro**: um passo que não cabe na memória é descartado com aviso, em vez de travar o programa. O
  limite de memória do desfazer agora conta tudo o que é guardado, e o padrão automático é um quarto da memória do
  computador.
- Quando a tela fica parada por muito tempo, o Tlender grava um registro do travamento só no seu computador (nunca é
  enviado), para ajudar a achar a causa.
- **Ray Tracing**: importar e apagar várias vezes o mesmo modelo não refaz mais a cena inteira, com bem menos travadas.
- Descartar as cópias empacotadas não apaga mais as imagens que só existem dentro do .tlend.
- O manual agora mostra o **negrito** em vez dos asteriscos.
- **Privacidade**: o pacote não leva mais o arquivo de símbolos (.pdb) nem caminhos de pastas do computador em que foi
  gerado.
- **Mocap**: o Tlender procura a instalação do RGB MoCap em todos os discos. Se não achar sozinho, na primeira vez
  pode pedir a pasta em Preferências > IA.

## O que ainda não está pronto {#pendente}
@kind melhoria
- Os nós **AO**, **Bevel** e **Wireframe** ainda não fazem efeito no render.
- Os grupos de nós ainda não têm editor visual.
- O Grease Pencil ainda não foi testado com caneta em todos os aparelhos.
