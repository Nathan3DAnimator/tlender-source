# Tlender 0.26
@date 2026-11-14
@summary Render mais limpo e mais rápido: vista nítida sem DLSS, árvore de luzes, Tempo real sem pontos brancos, olho de vidro e pelagem do .blend; barras em colunas, atalhos dos modificadores e organizar nodes.

Estas são as notas da versão 0.26: os três renderizadores com menos ruído e imagem mais fiel, a pelagem dos personagens
do Blender e uma interface mais fácil de organizar.

## Vista Renderizada nítida sem DLSS {#pt-sharp}
@kind correcao
Sem DLSS, o Ray Tracing e o Render X mostravam a vista borrada: a preferência Tamanho do pixel podia ficar em 8 (1/8 da
resolução). Ela volta para Automático, que agora renderiza cada pixel como o Blender, as opções dizem o que fazem e a
vista avisa quando está em resolução reduzida. A imagem mostra o ruído fino que vai limpando, como nos outros programas.

## Árvore de luzes {#pt-lighttree}
@kind desempenho
Cenas com muitas luzes ficam muito mais limpas: com 257 luzes, o ruído cai 4,5× com 64 amostras, por cerca de 10% a
mais de tempo. Vale para o Ray Tracing e o Render X.

## Tempo real sem pontos brancos {#rt-fireflies}
@kind correcao
Com DLSS ou TSR, cenas com muitas luzes pequenas ficavam cheias de pontos brancos, principalmente com a câmera andando.
A luz direta agora passa pelo filtro do motor antes do DLSS Ray Reconstruction, que também recebe a distância de cada
raio: numa cena de teste os pontos caíram de 1937 para 50 por quadro com a câmera andando, e de 123 para 16 parada.

## Olho de vidro e emissão no Tempo real {#rt-glass}
@kind correcao
Atrás de vidro (a córnea de um olho), o Tempo real agora segue o raio como o Ray Tracing: a íris aparece com as cores e
estrias certas, em vez de um disco preto. Reflexos e refrações mostram a emissão procedural de verdade.

## Pelagem do .blend {#blend-fur}
@kind novo
Personagens com pelagem por partículas do Blender (como o Foxy) chegam com o pelo: mesma quantidade de fios,
comprimento e cor, o Subdivision aplicado antes das partículas e os drivers do pelo indo e voltando no .blend. No Tempo
real os fios agora se espalham pelo corpo todo, em vez de ficarem num pedaço só.

## Barras em colunas {#ui-columns}
@kind melhoria
As categorias das barras de ferramentas podem ficar lado a lado: arraste uma categoria para o lado de outra e elas se
reorganizam, como as janelas. O padrão tem 3 colunas, e dá para voltar ao padrão.

## Atalhos de Shift, Ctrl e Alt na barra de status {#ui-modifiers}
@kind novo
Segurando Shift, Ctrl, Alt (ou uma combinação), a barra de status mostra o que dá para fazer com eles no editor e no
modo em que o mouse está, tirado do perfil de atalhos ativo.

## Organizar nodes {#nodes-arrange}
@kind novo
Em todos os editores de nodes, o botão Organizar deixa o gráfico legível de uma vez (colunas pela ordem dos nodes, sem
cruzar ligações), com desfazer. Teclas para os selecionados: Shift+O organizar tudo, Ctrl+Shift+O os selecionados,
Shift+Alt+H em linha, Shift+Alt+V em coluna (Ctrl+Shift+Alt+V no perfil Maya), Ctrl+Alt+H/V distribuir e Shift+Alt+J
encostar.

## Coleta de dados anônimos {#usage}
@kind novo
Na primeira abertura, uma janela pede permissão para enviar dados anônimos de uso: só o país e o estado de onde o
programa é aberto, com um identificador aleatório criado no aparelho. Nenhum IP ou dado pessoal é guardado. Os botões
Permitir e Agora não têm o mesmo peso, e a escolha muda em Preferências > Interface. Sem permissão, nada é enviado.

## Tamanho da atualização {#update-size}
@kind correcao
Ao baixar uma atualização, a janela mostrava sempre o tamanho do pacote inteiro. Agora mostra o tamanho do que é baixado
de fato (só os arquivos que mudaram).
