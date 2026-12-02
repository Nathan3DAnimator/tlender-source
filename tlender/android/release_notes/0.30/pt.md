# Tlender Mobile 0.30
@date 2026-11-27
@summary Rotoscopia mais simples, menos tropeços para quem começa, tutorial com exemplos e correções na troca de arquivos.

Estas são as notas da versão 0.30 do Tlender Mobile, com o que mudou desde a 0.29.

## Aba Recortar guiada {#recortar}
@kind melhoria
A rotoscopia ganhou a aba **Recortar**, com cinco passos marcados conforme você avança: abrir o vídeo, marcar com
pins, propagar, escolher a qualidade e usar o resultado. Abrir o vídeo já leva aos pins, e **Objeto** ou **Fundo** na
barra dizem se o toque marca o que fica ou o que sai. A caixa não apaga mais os pins. A qualidade virou só
**Rápida**, **Boa** ou **Máxima**, e o **Plano na câmera** fica no próprio editor. No celular o recorte usa o caminho
próprio (sem SAM 2 e sem ViTMatte).

## Propagar e exportar sem travar {#exportar}
@kind melhoria
Propagar e exportar o recorte não param mais a interface e podem ser cancelados. A exportação tem a opção de PNG RGBA
de 16 bits, segue o intervalo do vídeo e avisa se faltar recortar algum quadro.

## Menos tropeços para quem começa {#facilidade}
@kind melhoria
- A tela de render diz quantos quadros serão gravados e onde. O Android não grava MP4: o Tlender agora avisa isso e
  oferece o botão **Usar AVI**.
- Depois de gravar um vídeo, **Salvar uma cópia...** na janela de render tira o arquivo da pasta interna do app.
- Se os pesos automáticos falham, a mensagem diz o motivo.
- Ao definir o pai com a ordem de seleção trocada, as opções de deformar aparecem desativadas, com a ordem certa
  escrita.
- O menu da linha do tempo ganhou **Extrapolação**, para repetir um ciclo de animação.

## Primeiros passos, imagens no manual e projetos de exemplo {#aprender}
@kind novo
O manual ganhou o tutorial **Primeiros passos**, capturas (feitas no Tlender para PC) e links entre as páginas. A tela
de abertura tem a área **Aprender**, com o tutorial e dois projetos de exemplo (uma caneca e uma bola quicando), que
abrem sem nome para você salvar a sua cópia.

## IA (MCP) {#automacao}
@kind melhoria
Pelo MCP agora se consegue sair do Modo Edição, várias ações de tecla na mesma chamada entram numa fila, e há comandos
para criar ossos, parentear com pesos, posar, mudar materiais e ajustar o render.

## Troca com outros programas {#pipeline}
@kind correcao
- Alembic: ao exportar, a animação de shape keys numa malha sem armature não se perde mais.
- glTF: ao importar, a animação das shape keys de uma malha com armature não é mais descartada.
- Materiais com um fator multiplicando a textura mantêm a textura ao exportar para outros formatos; o fator em si não
  vai junto.

## Correções {#correcoes}
@kind correcao
O recorte fino da rotoscopia podia travar no meio do vídeo sem poder cancelar. O clique que fecha a tela inicial não
vira mais um pin. A interpolação das chaves informada pelo MCP vinha com os nomes trocados. Traduções da rotoscopia
corrigidas.
